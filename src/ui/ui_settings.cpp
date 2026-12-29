#include "ui/ui_settings.h"
#include "ui/ui_system_controls.h"
#include "ui/ui_shade.h"
#include "ui/ui_tag_reader.h"
#include "ui/ui_html_internal.h"
#include "ui/css_parser.h"
#include "ui/dom.h"
#include "core/app_manager.h"
#include "core/system_clock.h"
#include "console/console.h"
#include "hal/device.h"
#include "hal/display_hal.h"
#include <LittleFS.h>
#include <algorithm>
#include <cstdio>

namespace UI {
using namespace SystemControls;
namespace {

int px(int units) {
#ifdef TELA_DESKTOP_FONTS
    return (units * desktopFontScale() + 50) / 100;
#else
    return units;
#endif
}

bool compact() {
    return display_get_width() < px(400) || display_get_height() < px(340);
}

void changeText(lv_obj_t* label, const char* text) {
    if (label && std::string_view(lv_label_get_text(label)) != text)
        lv_label_set_text(label, text);
}

P::String storageSize(size_t bytes) {
    char text[32];
    if (bytes < 1024 * 1024) {
        snprintf(text, sizeof(text), "%u КБ", unsigned(bytes / 1024));
    } else {
        const auto tenths = unsigned((bytes / 1024 * 10 + 512) / 1024);
        snprintf(text, sizeof(text), "%u,%u МБ", tenths / 10, tenths % 10);
    }
    return text;
}

int wrap(int value, int first, int last) {
    const int count = last - first + 1;
    return first + (value - first + count) % count;
}

void roundButton(lv_obj_t* root, int left, int top, int size, const char* name, lv_event_cb_t action) {
    auto* button = surface(root, size, size, buttonColor, LV_RADIUS_CIRCLE);
    lv_obj_set_pos(button, left, top);
    lv_obj_center(icon(button, name, size * 2 / 3));
    lv_obj_add_event_cb(button, action, LV_EVENT_CLICKED, nullptr);
}

} // namespace

struct Settings::View {
    explicit View(lv_obj_t* panel) : root(panel) {
        app.viewport = root;
        app.sheet = &sheet;
        app.documentTree = Dom::createTree();
    }

    bool mount(const char* pageId) {
        File file = LittleFS.open("/system/settings.bax", "r");
        if (!file || !app.documentTree)
            return false;
        P::String bax(file.size(), '\0');
        const auto count = file.readBytes(bax.data(), bax.size());
        file.close();
        if (count != bax.size())
            return false;

        // Use the ordinary BAX builder, without clearing the application's
        // screen, starting a second script VM or registering global handlers.
        TagReader reader(bax);
        StartTag tag;
        while (!reader.done()) {
            if (reader.next(tag) != TagReader::Step::Tag)
                continue;
            if (tag.id != TagId::Page)
                continue;
            const auto body = reader.content(tag);
            if (tag.attrs.get("id") != pageId)
                continue;
            title = tag.attrs.get("title");
            Core::ViewScope scope(g_core, app, store);
            Dom::begin();
            Dom::element(root, "page", tag.attrs.text());
            parse_children(body.data(), body.size(), root);
            Dom::end();
            return !app.elements.empty();
        }
        return false;
    }

    struct Value {
        const char* id;
        lv_obj_t* label;
    };
    lv_obj_t* root;
    Css sheet;
    DynamicApp app;
    Store store{"Settings"};
    P::String title;
    P::Array<Value> values;
    lv_obj_t* fields[3]{};
    lv_obj_t* hint = nullptr;
};

Settings& Settings::instance() {
    static Settings settings;
    return settings;
}

const char* Settings::pageId() const {
    switch (page) {
        case Page::Main: return "main";
        case Page::Clock: return "clock";
        case Page::Display: return "display";
        case Page::Time: return "time";
        case Page::Date: return "date";
        case Page::Zone: return "zone";
        case Page::About: return "about";
        case Page::Calibration: return "calibration";
    }
    return "main";
}

bool Settings::editing() const {
    return page == Page::Time || page == Page::Date || page == Page::Zone;
}

bool Settings::onDisplayPage() const {
    return page == Page::Display;
}

void Settings::reset() {
    endCalibration();
    view.reset();
    page = Page::Main;
    invalid = false;
}

void Settings::navigate(Page target) {
    page = target;
    invalid = false;
    Shade::instance().show(Shade::Page::Settings);
}

bool Settings::back() {
    if (page == Page::Main)
        return false;
    if (page == Page::Calibration) {
        endCalibration();
        navigate(Page::Display);
        return true;
    }
    navigate(editing() ? Page::Clock : Page::Main);
    return true;
}

void Settings::render(lv_obj_t* root) {
    view = P::create<View>(root);
    const bool ready = view && view->mount(pageId());
    const int w = display_get_width();
    const int h = display_get_height();
    const int side = px(compact() ? 30 : 38);
    const int left = w * 4 / 100;
    const int top = (h * 18 / 100 - side) / 2;
    roundButton(root, left, top, side, "arrow_back", [](lv_event_t*) { Shade::instance().back(); });
    roundButton(root, w - left - side, top, side, "close", [](lv_event_t*) { Shade::instance().close(); });
    const char* title = ready ? view->title.c_str() : "Настройки";
    auto* heading = caption(root, title, compact() ? 16 : 24, white, true);
    lv_obj_update_layout(heading);
    lv_obj_align(heading, LV_ALIGN_TOP_MID, 0, top + (side - lv_obj_get_height(heading)) / 2);
    if (!ready) {
        lv_obj_center(caption(root, "Нет settings.bax", 16, muted));
        return;
    }
    lv_obj_update_layout(root);
    buildRows();
    if (page == Page::Calibration)
        buildCalibration();
    if (editing())
        buildEditor();
    updateClock();
}

void Settings::styleButton(lv_obj_t* button, lv_obj_t* text, const char* id) {
    const std::string_view action(id);
    const bool small = compact();
    const bool main = page == Page::Main;
    const bool moment = action == "time" || action == "date";
    const bool save = action == "save" || action == "lit" || action == "testLight";
    const int inset = px(small ? 12 : 20);
    const int font = small ? 14 : 18;
    const int x = lv_obj_get_x(button);
    const int y = lv_obj_get_y(button);
    const int width = lv_obj_get_width(button);
    const int height = lv_obj_get_height(button);
    lv_obj_remove_style_all(button);
    lv_obj_set_size(button, width, height);
    lv_obj_set_pos(button, x, y);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(save ? accent : buttonColor), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x426799), LV_STATE_PRESSED);
    lv_obj_set_style_radius(button, px(small ? 13 : 20), 0);
    lv_obj_set_style_text_font(text, Font::get(font, true), 0);
    lv_obj_set_style_text_color(text, lv_color_hex(white), 0);
    lv_obj_remove_flag(button, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(button, LV_OBJ_FLAG_CLICK_FOCUSABLE);
    lv_obj_add_event_cb(button, [](lv_event_t* e) {
        const auto* id = static_cast<const char*>(lv_event_get_user_data(e));
        instance().activate(id);
    }, LV_EVENT_CLICKED, const_cast<char*>(id));

    if (editing() || page == Page::Calibration) {
        lv_obj_center(text);
        return;
    }
    if (moment) {
        lv_obj_set_style_text_font(text, Font::get(small ? 14 : 22, true), 0);
        lv_obj_set_style_text_color(text, lv_color_hex(0x9fc1ff), 0);
        lv_obj_center(text);
        view->values.push_back({id, text});
        return;
    }
    auto* value = caption(button, "", small ? 12 : 16, muted);
    view->values.push_back({id, value});
    if (main) {
        const char* name = "info";
        if (action == "display")
            name = "light_mode";
        if (action == "clock")
            name = "schedule";
        const int d = px(small ? 32 : 46);
        auto* badge = surface(button, d, d, 0x304871, LV_RADIUS_CIRCLE);
        lv_obj_remove_flag(badge, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(badge, LV_ALIGN_LEFT_MID, inset, 0);
        lv_obj_center(icon(badge, name, px(small ? 20 : 28), 0xb9d3ff));
        const int start = 2 * inset + d;
        const int space = px(small ? 9 : 13);
        lv_obj_align(text, LV_ALIGN_LEFT_MID, start, -space);
        lv_obj_align(value, LV_ALIGN_LEFT_MID, start, space);
        lv_obj_align(icon(button, "chevron_right", px(small ? 18 : 24), muted), LV_ALIGN_RIGHT_MID, -inset, 0);
    } else {
        lv_obj_align(text, LV_ALIGN_LEFT_MID, inset, 0);
        lv_obj_align(value, LV_ALIGN_RIGHT_MID, -inset, 0);
    }
}
void Settings::buildRows() {
    const bool adjustable = Device::inst().canDimBacklight();
    const bool calibratable = adjustable && !compact() && display_get_height() >= px(440);
    for (auto& el : view->app.elements) {
        auto* text = el->obj();
        if (!text)
            continue;
        const bool hideCalibration = el->id == "calibrate" && !calibratable;
        if (hideCalibration || (el->id == "gradual" && !adjustable)) {
            lv_obj_add_flag(el->box().handle, LV_OBJ_FLAG_HIDDEN);
        } else if (el->parentObj) {
            styleButton(el->parentObj, text, el->id.c_str());
        } else if (page == Page::About) {
            const int font = compact() ? 14 : 18;
            lv_obj_set_style_text_font(text, Font::get(font), 0);
            lv_obj_set_style_text_color(text, lv_color_hex(muted), 0);
            auto* value = caption(view->root, "", font, white, true);
            lv_obj_align(value, LV_ALIGN_TOP_RIGHT, -display_get_width() * 7 / 100, lv_obj_get_y(text));
            view->values.push_back({el->id.c_str(), value});
        }
    }
    const auto& shade = Shade::instance();
    if (page == Page::Display) {
        Shade::instance().buildDisplaySlider();
        const auto minimum = Device::inst().backlightFloor();
        const auto status = std::to_string(minimum) + "%";
        setValue("calibrate", minimum ? status.c_str() : "Настроить");
        setValue("gradual", shade.m_gradualDim ? "Вкл." : "Выкл.");
        const auto delay = durationText(shade.m_sleepTimeout);
        setValue("sleep", shade.m_autoOff ? delay.c_str() : "Выкл.");
    } else if (page == Page::Main) {
        char text[48];
        snprintf(text, sizeof(text), "TelaOS %s", Console::OS_VERSION);
        setValue("about", text);
        setValue("display", adjustable ? "Яркость и автосон" : "Автосон");
    } else if (page == Page::About) {
        setValue("version", Console::OS_VERSION);
        setValue("chip", ESP.getChipModel());
        setValue("ram", storageSize(ESP.getFreeHeap()).c_str());
        setValue("psram", storageSize(ESP.getFreePsram()).c_str());
        setValue("storage", storageSize(LittleFS.usedBytes()).c_str());
    }
}

void Settings::setValue(const char* id, const char* text) {
    for (const auto& value : view->values) {
        if (std::string_view(value.id) == id) {
            changeText(value.label, text);
            break;
        }
    }
}

void Settings::updateClock() {
    if (!view || (page != Page::Main && page != Page::Clock))
        return;
    auto& clock = SystemClock::instance();
    const auto date = clock.local();
    char hour[16];
    clock.format(hour);
    char text[64];
    if (page == Page::Main) {
        snprintf(text, sizeof(text), "%s   %02d.%02d", hour, date.tm_mday, date.tm_mon + 1);
        setValue("clock", clock.valid() ? text : "Установить время");
        return;
    }
    snprintf(text, sizeof(text), "%02d.%02d.%04d", date.tm_mday, date.tm_mon + 1, date.tm_year + 1900);
    setValue("date", clock.valid() ? text : "Дата");
    setValue("time", clock.valid() ? hour : "Время");
    setValue("format", clock.twelveHour() ? "12 ч" : "24 ч");
    setValue("automatic", clock.automatic() ? "Вкл." : "Выкл.");
    const int offset = clock.offset();
    const int absolute = std::abs(offset);
    snprintf(text, sizeof(text), "UTC%c%02d:%02d", offset < 0 ? '-' : '+', absolute / 60, absolute % 60);
    setValue("zone", text);
}

void Settings::activate(std::string_view action) {
    auto& clock = SystemClock::instance();
    if (action == "clock")
        navigate(Page::Clock);
    else if (action == "display")
        navigate(Page::Display);
    else if (action == "about")
        navigate(Page::About);
    else if (action == "sleep")
        Shade::instance().show(Shade::Page::SleepDelay);
    else if (action == "calibrate") {
        lower = 0;
        upper = 100;
        probe = Probe::Ready;
        navigate(Page::Calibration);
    } else if (action == "testLight") {
        if (probe == Probe::Ready) {
            previewMinimum();
        } else if (probe == Probe::Done) {
            App::Manager::instance().systemConfig.set("display.pwm_min", upper);
            back();
        }
    } else if (action == "lit" || action == "dark") {
        answer(action == "lit");
    } else if (action == "gradual") {
        auto& shade = Shade::instance();
        shade.m_gradualDim = !shade.m_gradualDim;
        App::Manager::instance().systemConfig.set("power.gradual_dim", shade.m_gradualDim);
        setValue("gradual", shade.m_gradualDim ? "Вкл." : "Выкл.");
    } else if (action == "format") {
        clock.setTwelveHour(!clock.twelveHour());
        updateClock();
    } else if (action == "automatic") {
        if (!clock.automatic())
            clock.useAutomaticTime();
        else if (clock.valid())
            clock.setLocal(clock.local());
        else
            activate("date");
        updateClock();
    } else if (action == "time" || action == "date") {
        draft = clock.local();
        if (!clock.valid()) {
            draft = {};
            draft.tm_year = 126;
            draft.tm_mday = 1;
        }
        navigate(action == "time" ? Page::Time : Page::Date);
    } else if (action == "zone") {
        zone = clock.offset();
        navigate(Page::Zone);
    } else if (action == "autoZone") {
        clock.setZone(SystemClock::automaticZone);
        navigate(Page::Clock);
    } else if (action == "save") {
        apply();
    }
}

void Settings::buildCalibration() {
    auto* root = view->root;
    auto* mark = caption(root, "TelaOS", 32, white, true);
    lv_obj_align(mark, LV_ALIGN_TOP_MID, 0, display_get_height() / 4);
    view->hint = caption(root, "", 18, muted);
    lv_obj_set_width(view->hint, lv_pct(92));
    lv_obj_set_style_text_align(view->hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(view->hint);
    updateCalibration();
}

void Settings::updateCalibration() {
    const char* hint = "";
    switch (probe) {
        case Probe::Ready: hint = "Яркость изменится на 2 секунды.\nЗапомните, видна ли надпись.\nБудет до семи проверок."; break;
        case Probe::Testing: hint = "Смотрите на надпись"; break;
        case Probe::Answer: hint = "Была видна надпись TelaOS?"; break;
        case Probe::Done: hint = "Проверка завершена.\nСохранить найденный минимум?"; break;
        case Probe::Idle: return;
    }
    changeText(view->hint, hint);
    lv_obj_center(view->hint);
    for (const auto& el : view->app.elements) {
        if (!el->parentObj)
            continue;
        const bool main = el->id == "testLight";
        const bool action = probe == Probe::Ready || probe == Probe::Done;
        const bool visible = main ? action : probe == Probe::Answer;
        if (main)
            changeText(el->obj(), probe == Probe::Done ? "Сохранить" : "Начать");
        if (visible)
            lv_obj_remove_flag(el->parentObj, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(el->parentObj, LV_OBJ_FLAG_HIDDEN);
    }
}

void Settings::previewMinimum() {
    // Record an answer only at full brightness, so a black screen is always recoverable.
    testTimer = lv_timer_create([](lv_timer_t*) {
        auto& self = instance();
        self.testTimer = nullptr;
        display_set_brightness(255);
        self.probe = Probe::Answer;
        self.updateCalibration();
    }, 2000, nullptr);
    if (!testTimer)
        return;
    lv_timer_set_repeat_count(testTimer, 1);
    sample = (lower + upper) / 2;
    probe = Probe::Testing;
    updateCalibration();
    Device::inst().beginBacklightProbe();
    display_set_brightness((sample * 255 + 99) / 100);
}

void Settings::answer(bool visible) {
    if (probe != Probe::Answer)
        return;
    if (visible)
        upper = sample;
    else
        lower = sample;
    if (upper - lower > 1) {
        previewMinimum();
        return;
    }
    probe = Probe::Done;
    updateCalibration();
}

void Settings::endCalibration() {
    if (probe == Probe::Idle)
        return;
    if (testTimer) {
        lv_timer_delete(testTimer);
        testTimer = nullptr;
    }
    probe = Probe::Idle;
    auto& config = App::Manager::instance().systemConfig;
    Device::inst().setBacklightFloor(config.getInt("display.pwm_min"));
    display_set_brightness(Shade::instance().m_userBrightness);
}

void Settings::apply() {
    auto& clock = SystemClock::instance();
    if (page == Page::Zone) {
        clock.setZone(zone);
        navigate(Page::Clock);
        return;
    }
    if (page == Page::Time)
        draft.tm_sec = 0;
    if (page == Page::Date && clock.valid()) {
        const auto current = clock.local();
        draft.tm_hour = current.tm_hour;
        draft.tm_min = current.tm_min;
        draft.tm_sec = current.tm_sec;
    }
    if (clock.setLocal(draft)) {
        navigate(Page::Clock);
    } else {
        invalid = true;
        refreshEditor();
    }
}
void Settings::buildEditor() {
    const bool date = page == Page::Date;
    const bool small = compact();
    const int count = date ? 3 : 2;
    const int w = display_get_width();
    const int h = display_get_height();
    const int gap = px(small ? 6 : 12);
    const int column = (w * 92 / 100 + gap) / count;
    const int height = h * 42 / 100;
    const int buttonHeight = height * 32 / 100;
    for (int i = 0; i < count; ++i) {
        auto* box = surface(view->root, column - gap, height, buttonColor, px(small ? 14 : 20));
        lv_obj_set_pos(box, w * 4 / 100 + column * i, h * 20 / 100);
        auto* value = caption(box, "", small ? 22 : 36, white, true);
        lv_obj_center(value);
        view->fields[i] = value;
        for (int delta : {-1, 1}) {
            auto* key = surface(box, column - gap, buttonHeight, 0x30405a, px(small ? 10 : 14));
            lv_obj_set_style_bg_color(key, lv_color_hex(accent), LV_STATE_PRESSED);
            lv_obj_set_y(key, delta > 0 ? 0 : height - buttonHeight);
            const char* symbol = delta > 0 ? "add" : "remove";
            lv_obj_center(icon(key, symbol, px(small ? 20 : 28), 0xbcd4ff));
            const intptr_t step = (i + 1) * delta;
            auto* data = reinterpret_cast<void*>(step);
            auto change = [](lv_event_t* e) {
                const auto step = reinterpret_cast<intptr_t>(lv_event_get_user_data(e));
                instance().changeField(std::abs(int(step)) - 1, step > 0 ? 1 : -1);
            };
            lv_obj_add_event_cb(key, change, LV_EVENT_PRESSED, data);
#ifndef LVGL_MOCK_ENABLED
            lv_obj_add_event_cb(key, change, LV_EVENT_LONG_PRESSED_REPEAT, data);
#endif
        }
    }
    view->hint = caption(view->root, "", small ? 12 : 16, muted);
    lv_obj_align(view->hint, LV_ALIGN_CENTER, 0, h * 20 / 100);
    refreshEditor();
}

void Settings::refreshEditor() {
    auto field = [&](int index, const char* format, int value) {
        char text[16];
        snprintf(text, sizeof(text), format, value);
        changeText(view->fields[index], text);
    };
    const char* hint;
    if (page == Page::Zone) {
        field(0, zone < 0 ? "−%02d" : "+%02d", std::abs(zone) / 60);
        field(1, "%02d", std::abs(zone) % 60);
        const bool automatic = SystemClock::instance().zoneAutomatic();
        hint = automatic ? "Пояс задан автоматически" : "Смещение от UTC";
    } else if (page == Page::Date) {
        field(0, "%02d", draft.tm_mday);
        field(1, "%02d", draft.tm_mon + 1);
        field(2, "%04d", draft.tm_year + 1900);
        hint = "День  ·  Месяц  ·  Год";
    } else {
        field(0, "%02d", draft.tm_hour);
        field(1, "%02d", draft.tm_min);
        hint = "Часы  ·  Минуты  (24 ч)";
    }
    changeText(view->hint, invalid ? "Недопустимое время" : hint);
}

void Settings::changeField(int index, int delta) {
    invalid = false;
    if (page == Page::Zone) {
        const int step = index == 0 ? 60 : 15;
        zone = std::clamp(zone + delta * step, -12 * 60, 14 * 60);
    } else if (page == Page::Time) {
        if (index == 0)
            draft.tm_hour = wrap(draft.tm_hour + delta, 0, 23);
        else
            draft.tm_min = wrap(draft.tm_min + delta, 0, 59);
    } else {
        if (index == 1)
            draft.tm_mon = wrap(draft.tm_mon + delta, 0, 11);
        if (index == 2) {
            const int min = SystemClock::firstYear - 1900;
            const int max = SystemClock::lastYear - 1900;
            draft.tm_year = wrap(draft.tm_year + delta, min, max);
        }
        const int days = SystemClock::monthLength(draft.tm_year + 1900, draft.tm_mon + 1);
        if (index == 0)
            draft.tm_mday = wrap(draft.tm_mday + delta, 1, days);
        else
            draft.tm_mday = std::min(draft.tm_mday, days);
    }
    refreshEditor();
}

} // namespace UI
