#include "ui/ui_clipboard.h"
#ifndef LVGL_MOCK_ENABLED
#include "ui/ui_text_edit.h"
#include "ui/ui_html_flow.h"
#include "core/app_manager.h"
#include "core/core.h"
#include "ui/ui_system_controls.h"

namespace UI::ClipboardMenu {
namespace {

using namespace UI::SystemControls;

class Menu {
public:
    bool active() const { return overlay != nullptr; }
    void open(lv_obj_t* target, lv_point_t point);
    void perform(Action action);
    void close();
#ifdef TELAOS_SIM
    lv_obj_t* control(Action action) const;
#endif

private:
    void showFieldActions();
    void showParagraph();
    void button(lv_obj_t* bar, const char* text, Action action, int index, int count);
    static void sourceDeleted(lv_event_t* e);

    int32_t pressY = 0;
    lv_obj_t* overlay = nullptr;
    lv_obj_t* source = nullptr;
    lv_obj_t* preview = nullptr;
    lv_obj_t* toolbar = nullptr;
    lv_obj_t* keyboard = nullptr;
    lv_obj_t* header = nullptr;
};

Menu menu;

bool isField(lv_obj_t* obj) {
    return lv_obj_check_type(obj, &lv_textarea_class);
}

// Labels and formatted runs are normally transparent to pointer hit testing.
// Only walk the branch under the pointer. Never make text itself clickable.
lv_obj_t* textAt(lv_obj_t* obj, const lv_point_t& point) {
    if (!obj || lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN))
        return nullptr;
    if (lv_obj_has_state(obj, LV_STATE_DISABLED))
        return nullptr;
    lv_area_t box;
    lv_obj_get_coords(obj, &box);
    const bool outside = point.x < box.x1 || point.x > box.x2 || point.y < box.y1 || point.y > box.y2;
    if (outside)
        return nullptr;
    if (isField(obj) || lv_obj_check_type(obj, &lv_label_class))
        return obj;
#if LV_USE_SPAN
    if (lv_obj_check_type(obj, &lv_spangroup_class))
        return obj;
#endif
    const bool control = lv_obj_check_type(obj, &lv_button_class) || lv_obj_check_type(obj, &lv_keyboard_class)
                      || lv_obj_check_type(obj, &lv_dropdown_class);
    if (control)
        return nullptr;
    for (auto i = lv_obj_get_child_count(obj); i > 0; --i) {
        if (auto* text = textAt(lv_obj_get_child(obj, i - 1), point))
            return text;
    }
    return nullptr;
}

// The bundled icon font has no select-all glyph. Draw an outlined selection
// inside a dashed rectangle, at the same weight as the clipboard glyphs.
void drawSelectAll(lv_event_t* e) {
    auto* key = static_cast<lv_obj_t*>(lv_event_get_target(e));
    lv_area_t bounds;
    lv_obj_get_coords(key, &bounds);
    const int x = (bounds.x1 + bounds.x2 + 1) / 2 - 11;
    const int y = (bounds.y1 + bounds.y2 + 1) / 2 - 11;
    auto* layer = lv_event_get_layer(e);
    lv_draw_rect_dsc_t fill;
    lv_draw_rect_dsc_init(&fill);
    fill.bg_color = lv_color_hex(white);
    auto line = [&](int dx, int dy, int w, int h) {
        const lv_area_t area{x + dx, y + dy, x + dx + w - 1, y + dy + h - 1};
        lv_draw_rect(layer, &fill, &area);
    };
    for (int p = 0; p < 22; p += 6) {
        line(p, 0, 4, 2);
        line(p, 20, 4, 2);
        line(0, p, 2, 4);
        line(20, p, 2, 4);
    }
    line(5, 5, 12, 2);
    line(5, 15, 12, 2);
    line(5, 7, 2, 8);
    line(15, 7, 2, 8);
}

void Menu::button(lv_obj_t* bar, const char* text, Action action, int index, int count) {
    const int w = (lv_obj_get_width(bar) - 6) / count;
    const bool primary = action == Action::Paste || (preview && action == Action::Copy);
    auto* key = surface(bar, w - 4, lv_obj_get_height(bar) - 10, primary ? accent : buttonColor, 10);
    lv_obj_set_pos(key, 5 + index * w, 5);
    lv_obj_set_style_bg_color(key, lv_color_hex(0x507ee0), LV_STATE_PRESSED);
    if (preview) {
        lv_obj_center(caption(key, text, w < 130 ? 14 : 16));
    } else if (action == Action::SelectAll) {
        lv_obj_add_event_cb(key, drawSelectAll, LV_EVENT_DRAW_MAIN, nullptr);
    } else {
        const char* name = "content_copy";
        if (action == Action::Cut)
            name = "content_cut";
        else if (action == Action::Paste)
            name = "content_paste";
        if (Font::iconCode(name)) {
            lv_obj_center(icon(key, name, 24));
        } else {
            lv_obj_center(caption(key, text, 12));
        }
    }
    lv_obj_set_user_data(key, reinterpret_cast<void*>(static_cast<intptr_t>(action)));
    lv_obj_add_event_cb(key, [](lv_event_t* event) {
        auto* button = static_cast<lv_obj_t*>(lv_event_get_target(event));
        const auto value = reinterpret_cast<intptr_t>(lv_obj_get_user_data(button));
        menu.perform(static_cast<Action>(value));
    }, LV_EVENT_CLICKED, nullptr);
}

#ifdef TELAOS_SIM
lv_obj_t* Menu::control(Action action) const {
    if (!toolbar)
        return nullptr;
    for (uint32_t i = 0; i < lv_obj_get_child_count(toolbar); ++i) {
        auto* key = lv_obj_get_child(toolbar, i);
        const auto value = reinterpret_cast<intptr_t>(lv_obj_get_user_data(key));
        if (static_cast<Action>(value) == action)
            return key;
    }
    return nullptr;
}
#endif

void Menu::showFieldActions() {
    TextEdit edit(source);
    const bool selected = !edit.selection().empty() && !edit.password();
    const bool writable = !edit.readOnly();
    const bool canSelect = *lv_textarea_get_text(source) && !edit.password() && !selected;
    const int count = selected + (selected && writable) + writable + canSelect;
    if (!count) {
        close();
        return;
    }
    const int height = lv_obj_get_height(overlay);
    const int width = lv_obj_get_width(overlay);
    const int h = height < 300 ? 48 : 58;
    const int w = std::min(width - 8, count * (h + 8) + 6);
    lv_area_t field;
    lv_obj_get_coords(source, &field);
    const bool useHeader = keyboard && field.y2 >= height - h - 6 && field.y1 > h;
    if (useHeader) {
        // On a small screen the last lines of a tall editor reach the bottom.
        header = surface(overlay, width, h, panelColor, 0);
        toolbar = surface(header, w, h, panelColor);
        lv_obj_center(toolbar);
    } else {
        toolbar = surface(overlay, w, h, panelColor);
        int top = pressY > h + 18 ? pressY - h - 14 : pressY + 14;
        if (keyboard)
            top = height - h - 6;
        lv_obj_align(toolbar, LV_ALIGN_TOP_MID, 0, std::clamp(top, 0, std::max(0, height - h)));
    }
    lv_obj_update_layout(toolbar);
    int index = 0;
    if (canSelect)
        button(toolbar, "Выделить всё", Action::SelectAll, index++, count);
    if (selected)
        button(toolbar, "Копировать", Action::Copy, index++, count);
    if (selected && writable)
        button(toolbar, "Вырезать", Action::Cut, index++, count);
    if (writable)
        button(toolbar, "Вставить", Action::Paste, index, count);
}

void Menu::showParagraph() {
    const auto text = HtmlFlow::getText(source);
    if (text.empty()) {
        close();
        return;
    }
    const int width = lv_obj_get_width(overlay);
    const bool small = width < 360;
    const int w = std::min(width - (small ? 20 : 60), 456);
    const int inset = small ? 10 : 16;
    const int header = small ? 42 : 54;
    const int footer = small ? 58 : 72;
    const auto* font = Font::get(small ? 16 : 20);
    lv_point_t size;
    lv_text_get_size(&size, text.c_str(), font, 0, 2, w - 2 * inset - 24, LV_TEXT_FLAG_NONE);
    const int limit = std::min<int>(lv_obj_get_height(overlay) - 24, 340);
    const int h = std::min(limit, header + footer + size.y + 26);
    auto* box = surface(overlay, w, h, panelColor, small ? 16 : 22);
    lv_obj_center(box);
    auto* glyph = icon(box, "content_copy", small ? 18 : 24, 0x9ec2ff);
    lv_obj_set_pos(glyph, inset + 2, small ? 10 : 14);
    auto* title = caption(box, "Копирование", small ? 16 : 20, white, true);
    lv_obj_set_pos(title, inset + (small ? 27 : 36), small ? 11 : 14);
    preview = lv_textarea_create(box);
    lv_obj_set_size(preview, w - 2 * inset, h - header - footer);
    lv_obj_set_pos(preview, inset, header);
    lv_obj_set_style_bg_color(preview, lv_color_hex(0x0b111e), 0);
    lv_obj_set_style_pad_all(preview, 11, 0);
    lv_obj_set_style_radius(preview, 10, 0);
    lv_obj_set_style_border_width(preview, 0, 0);
    lv_obj_set_style_text_color(preview, lv_color_white(), 0);
    lv_obj_set_style_text_font(preview, font, 0);
    lv_obj_set_style_text_line_space(preview, 2, 0);
    lv_obj_set_style_bg_opa(preview, LV_OPA_TRANSP, LV_PART_CURSOR);
    TextEdit(preview).enableSelection();
    lv_textarea_set_text(preview, text.c_str());
    lv_textarea_set_cursor_pos(preview, 0);
    TextEdit(preview).select(0, lv_text_get_encoded_length(text.c_str()));
    toolbar = surface(box, w - 2 * inset + 10, small ? 48 : 54, panelColor);
    lv_obj_align(toolbar, LV_ALIGN_BOTTOM_MID, 0, 5 - inset);
    lv_obj_update_layout(toolbar);
    button(toolbar, "Отмена", Action::Close, 0, 2);
    button(toolbar, "Копировать", Action::Copy, 1, 2);
}

void Menu::open(lv_obj_t* target, lv_point_t point) {
    const bool ignore = !target || active() || App::Manager::instance().inLauncher();
    if (ignore)
        return;
    if (lv_obj_get_screen(target) != lv_screen_active())
        return;
    source = textAt(target, point);
    if (!source)
        return;
    lv_obj_add_event_cb(source, sourceDeleted, LV_EVENT_DELETE, nullptr);
    overlay = surface(lv_layer_top(), lv_pct(100), lv_pct(100), 0x060b16);
    lv_obj_set_style_radius(overlay, 0, 0);
    lv_obj_set_style_bg_opa(overlay, isField(source) ? LV_OPA_10 : LV_OPA_70, 0);
    lv_obj_add_event_cb(overlay, [](lv_event_t*) { menu.close(); }, LV_EVENT_CLICKED, nullptr);
    lv_obj_update_layout(overlay);
    pressY = point.y;
    if (!isField(source)) {
        showParagraph();
        return;
    }
    for (auto* kb : g_core.app().keyboards) {
        const bool attached = lv_keyboard_get_textarea(kb) == source && lv_obj_is_visible(kb);
        if (attached) {
            keyboard = kb;
            lv_obj_add_flag(kb, LV_OBJ_FLAG_HIDDEN);
            break;
        }
    }
    showFieldActions();
}

void Menu::sourceDeleted(lv_event_t*) {
    menu.source = nullptr;
    menu.close();
}

void Menu::close() {
    if (source)
        lv_obj_remove_event_cb(source, sourceDeleted);
    const bool restore = source && keyboard && lv_obj_is_valid(keyboard) &&
                         lv_keyboard_get_textarea(keyboard) == source;
    if (restore)
        lv_obj_remove_flag(keyboard, LV_OBJ_FLAG_HIDDEN);
    source = preview = toolbar = keyboard = header = nullptr;
    auto* old = overlay;
    overlay = nullptr;
    if (old)
        lv_obj_delete(old);
}

void Menu::perform(Action action) {
    if (!active())
        return;
    auto* field = preview ? preview : source;
    TextEdit edit(field);
    if (action == Action::SelectAll) {
        if (edit.password())
            return;
        const auto end = lv_text_get_encoded_length(lv_textarea_get_text(field));
        lv_textarea_set_cursor_pos(field, 0);
        edit.select(0, end);
        if (!preview) {
            lv_obj_delete(header ? header : toolbar);
            header = nullptr;
            showFieldActions();
        }
        return;
    }
    if (action == Action::Copy) {
        if (preview && edit.selection().empty())
            edit.selectAll();
        edit.copy();
    }
    const bool writable = !preview && !edit.readOnly();
    close();
    if (!writable)
        return;
    if (action == Action::Cut)
        edit.copy(true);
    else if (action == Action::Paste)
        edit.paste();
}

void longPress(lv_event_t* event) {
    auto* pointer = static_cast<lv_indev_t*>(lv_event_get_target(event));
    lv_point_t point;
    lv_indev_get_point(pointer, &point);
    auto* target = static_cast<lv_obj_t*>(lv_event_get_param(event));
    if (menu.active())
        return;
    menu.open(target, point);
    if (menu.active()) {
        lv_indev_stop_processing(pointer);
        lv_indev_wait_release(pointer);
    }
}
} // namespace

void init() {
    for (auto* p = lv_indev_get_next(nullptr); p; p = lv_indev_get_next(p)) {
        if (lv_indev_get_type(p) == LV_INDEV_TYPE_POINTER)
            lv_indev_add_event_cb(p, longPress, LV_EVENT_LONG_PRESSED, nullptr);
    }
}

bool active() { return menu.active(); }
#ifdef TELAOS_SIM
lv_obj_t* control(Action action) { return menu.control(action); }
#endif
void perform(Action action) { menu.perform(action); }

void openAt(int32_t x, int32_t y) {
    lv_point_t point{x, y};
    if (lv_indev_search_obj(lv_layer_top(), &point))
        return;
    menu.open(lv_indev_search_obj(lv_screen_active(), &point), point);
}
} // namespace UI::ClipboardMenu
#else
namespace UI::ClipboardMenu {
void init() {}
}
#endif
