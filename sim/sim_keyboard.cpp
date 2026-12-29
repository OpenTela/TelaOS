#include "sim_keyboard.h"

#include "core/core.h"
#include "ui/ui_shade.h"
#if __has_include("ui/ui_webview.h")
#include "ui/ui_webview.h"
#endif
#include "sim_heap.h"
#include "sim_stack.h"

#include "lvgl.h"
#include "../src/ui/ui_text_edit.h"
#if __has_include("ui/ui_clipboard.h")
#include "ui/ui_clipboard.h"
#endif

#include <SDL.h>
#include <algorithm>
#include <string_view>

namespace Sim {
namespace {

struct Focus {
    lv_obj_t* field = nullptr;
    lv_obj_t* keyboard = nullptr;
};

// Inactive LVGL tabs and tiles are scrolled away, not marked HIDDEN.
// Check the selected page, since Excel intentionally focuses an offscreen input.
bool onActivePage(lv_obj_t* field) {
    for (auto* obj = field; obj; obj = lv_obj_get_parent(obj)) {
        auto* parent = lv_obj_get_parent(obj);
        if (!parent)
            break;
        if (lv_obj_check_type(parent, &lv_tileview_class)) {
            if (lv_tileview_get_tile_act(parent) != obj)
                return false;
        }
        auto* tabs = lv_obj_get_parent(parent);
        if (!tabs || !lv_obj_check_type(tabs, &lv_tabview_class))
            continue;
        if (parent == lv_tabview_get_content(tabs)) {
            const auto index = lv_tabview_get_tab_active(tabs);
            if (lv_obj_get_child(parent, index) != obj)
                return false;
        }
    }
    return true;
}

bool active(lv_obj_t* field) {
    if (!field || lv_obj_get_screen(field) != lv_screen_active())
        return false;
    for (auto* object = field; object; object = lv_obj_get_parent(object)) {
        const bool hiddenOrDisabled = lv_obj_has_flag(object, LV_OBJ_FLAG_HIDDEN) || lv_obj_has_state(object, LV_STATE_DISABLED);
        if (hiddenOrDisabled)
            return false;
    }
    return onActivePage(field);
}

bool editable(lv_obj_t* field) {
    return field && lv_obj_check_type(field, &lv_textarea_class) &&
           !lv_obj_has_flag(field, LV_OBJ_FLAG_USER_4) && active(field);
}

lv_obj_t* defaultInput() {
    auto& app = g_core.app();
    for (int index : app.defaultInputs) {
        auto* field = app.elementAt(index)->obj();
        if (editable(field))
            return field;
    }
    return nullptr;
}

bool matchesKey(std::string_view keys, std::string_view key) {
    while (!keys.empty()) {
        const auto end = keys.find(' ');
        if (keys.substr(0, end) == key)
            return true;
        if (end == keys.npos)
            break;
        keys.remove_prefix(end + 1);
    }
    return false;
}

lv_obj_t* bindingTarget(std::string_view key, bool inputs) {
    auto& app = g_core.app();
    for (const auto& binding : app.keyButtons) {
        if (!matchesKey(binding.keys.c_str(), key))
            continue;
        auto* el = app.elementAt(binding.index);
        if (!el)
            continue;
        auto* target = el->parentObj;
        if (!target && inputs && editable(el->obj()))
            target = el->obj();
        if (active(target) && lv_obj_is_visible(target))
            return target;
    }
    return nullptr;
}

void pressButton(const EditInput& input) {
    std::string_view key;
    switch (input.key) {
        case EditKey::Text: key = input.text; break;
        case EditKey::Enter: key = "Enter"; break;
        case EditKey::Backspace: key = "Backspace"; break;
        case EditKey::Delete: key = "Delete"; break;
        default: return;
    }
    if (auto* button = bindingTarget(key, false))
        lv_obj_send_event(button, LV_EVENT_CLICKED, nullptr);
}

Focus focus() {
    if (!lv_is_initialized() || !lv_display_get_default())
        return {};
    for (auto* keyboard : g_core.app().keyboards) {
        // A newly focused keyboard has no layout until the next refresh.
        // Its field's ancestors tell us whether the page is active.
        if (keyboard && !lv_obj_has_flag(keyboard, LV_OBJ_FLAG_HIDDEN)) {
            auto* field = lv_keyboard_get_textarea(keyboard);
            if (editable(field))
                return {field, keyboard};
        }
    }
    return {};
}

// Treat letters and numbers from non-ASCII layouts as part of a word too.
bool wordCharacter(uint32_t code) {
    return code >= 128 || (code >= 'a' && code <= 'z') || (code >= 'A' && code <= 'Z') ||
           (code >= '0' && code <= '9') || code == '_';
}

uint32_t wordEdge(lv_obj_t* field, bool right) {
    const char* text = lv_textarea_get_text(field);
    const auto cursor = lv_textarea_get_cursor_pos(field);
    auto byte = lv_text_encoded_get_byte_id(text, cursor);
    auto result = cursor;
    if (right) {
        while (text[byte] && wordCharacter(lv_text_encoded_next(text, &byte)))
            ++result;
        byte = lv_text_encoded_get_byte_id(text, result);
        while (text[byte] && !wordCharacter(lv_text_encoded_next(text, &byte)))
            ++result;
    } else {
        while (byte && !wordCharacter(lv_text_encoded_prev(text, &byte)))
            --result;
        byte = lv_text_encoded_get_byte_id(text, result);
        while (byte && wordCharacter(lv_text_encoded_prev(text, &byte)))
            --result;
    }
    return result;
}

void move(lv_obj_t* field, const EditInput& input) {
    const auto cursor = lv_textarea_get_cursor_pos(field);
    UI::TextEdit edit(field);
    const auto range = edit.selection();
    const auto anchor = !range.empty() && cursor == range.first ? range.last
                       : !range.empty() ? range.first : cursor;
    const bool horizontal = input.key == EditKey::Left || input.key == EditKey::Right;
    if (!input.shift && horizontal && !range.empty()) {
        lv_textarea_set_cursor_pos(field, input.key == EditKey::Left ? range.first : range.last);
    } else if (input.word && horizontal) {
        lv_textarea_set_cursor_pos(field, wordEdge(field, input.key == EditKey::Right));
    } else {
        switch (input.key) {
            case EditKey::Left: lv_textarea_cursor_left(field); break;
            case EditKey::Right: lv_textarea_cursor_right(field); break;
            case EditKey::Up: lv_textarea_cursor_up(field); break;
            case EditKey::Down: lv_textarea_cursor_down(field); break;
            case EditKey::Home: lv_textarea_set_cursor_pos(field, 0); break;
            case EditKey::End: lv_textarea_set_cursor_pos(field, LV_TEXTAREA_CURSOR_LAST); break;
            default: break;
        }
    }
    if (input.shift)
        edit.select(anchor, lv_textarea_get_cursor_pos(field));
    else
        lv_textarea_clear_selection(field);
}

void leaveField(lv_obj_t* current) {
    if (!current)
        return;
    lv_indev_reset(nullptr, current);
    lv_obj_send_event(current, LV_EVENT_DEFOCUSED, nullptr);
}

void activateShortcut(std::string_view key) {
    auto* target = bindingTarget(key, true);
    if (!target)
        return;
    leaveField(focus().field);
    if (!lv_obj_is_valid(target) || !active(target))
        return;
    const bool field = lv_obj_check_type(target, &lv_textarea_class);
    lv_obj_send_event(target, field ? LV_EVENT_FOCUSED : LV_EVENT_CLICKED, nullptr);
}

void tab(lv_obj_t* current, bool reverse) {
    const auto& app = g_core.app();
    P::Array<lv_obj_t*> fields;
    for (const auto& element : app.elements) {
        auto* obj = element->obj();
        if (obj && lv_obj_check_type(obj, &lv_textarea_class))
            fields.push_back(obj);
#if __has_include("ui/ui_webview.h")
        UI::WebView::appendInputs(obj, fields);
#endif
    }
    const int count = static_cast<int>(fields.size());
    const int step = reverse ? -1 : 1;
    int index = reverse ? count : -1;
    for (int i = 0; current && i < count; ++i) {
        if (fields[i] == current) {
            index = i;
            break;
        }
    }
    for (int i = 0; i < count; ++i) {
        index = (index + step + count) % count;
        auto* field = fields[index];
        if (!editable(field) || !lv_obj_is_visible(field))
            continue;
        if (current == field)
            return;
        leaveField(current);
        if (lv_obj_is_valid(field) && editable(field))
            lv_obj_send_event(field, LV_EVENT_FOCUSED, nullptr);
        return;
    }
}

class DesktopClipboard final : public Clipboard::Host {
public:
    bool writeText(const char* text) override {
        bool copied = false;
        SimStack::onHost([&] {
            SimHeap::Host host;
            copied = SDL_SetClipboardText(text) == 0;
        });
        return copied;
    }

    P::String readText() override {
        std::string text;
        SimStack::onHost([&] {
            SimHeap::Host host;
            char* value = SDL_GetClipboardText();
            if (value) {
                text = value;
                SDL_free(value);
            }
        });
        return P::String(text);
    }
};

}  // namespace

void connectClipboard() {
    static DesktopClipboard desktop;
    Clipboard::system().attach(desktop);
}

bool hasKeyButtons() { return !g_core.app().keyButtons.empty(); }
bool hasShortcut(std::string_view key) {
    return lv_is_initialized() && bindingTarget(key, true) != nullptr;
}
bool hasDefaultInput() { return defaultInput() != nullptr; }

void dismissInactiveKeyboards() {
    for (auto* kb : g_core.app().keyboards) {
        if (!kb || lv_obj_has_flag(kb, LV_OBJ_FLAG_HIDDEN))
            continue;
        auto* field = lv_keyboard_get_textarea(kb);
        if (field && !onActivePage(field)) {
            // A wheel or Ctrl+Tab does not move LVGL's last pointer focus.
            // Without clearing it, clicking the same field again skips FOCUSED.
            leaveField(field);
        }
    }
}

std::optional<InputBounds> keyboardInputBounds() {
    const auto target = focus();
    if (!target.field)
        return {};
    lv_area_t area{};
    const auto* anchor = lv_obj_is_visible(target.field) ? target.field : target.keyboard;
    lv_obj_get_coords(anchor, &area);
    return InputBounds{target.field, area.x1, area.y1, lv_area_get_width(&area), lv_area_get_height(&area)};
}

void applyKeyboardInput(const EditInput& input) {
    if (Shade::instance().isOpen()) {
        if (input.key == EditKey::Cancel) {
#if __has_include("ui/ui_system_controls.h")
            Shade::instance().back();
#else
            Shade::instance().close();
#endif
        }
        return;
    }
#if __has_include("ui/ui_clipboard.h")
    if (UI::ClipboardMenu::active()) {
        using Action = UI::ClipboardMenu::Action;
        switch (input.key) {
            case EditKey::SelectAll: UI::ClipboardMenu::perform(Action::SelectAll); break;
            case EditKey::Copy: UI::ClipboardMenu::perform(Action::Copy); break;
            case EditKey::Cut: UI::ClipboardMenu::perform(Action::Cut); break;
            case EditKey::Paste: UI::ClipboardMenu::perform(Action::Paste); break;
            case EditKey::Cancel: UI::ClipboardMenu::perform(Action::Close); break;
            default: break;
        }
        return;
    }
#endif
    if (input.key == EditKey::Shortcut) {
        activateShortcut(input.text);
        return;
    }
    auto target = focus();
    if (input.key == EditKey::Tab) {
        tab(target.field, input.shift);
        return;
    }
    if (!target.field) {
        auto* start = defaultInput();
        if (!start) {
            pressButton(input);
            return;
        }
        lv_obj_send_event(start, LV_EVENT_FOCUSED, nullptr);
        target = focus();
    }
    auto* field = target.field;
    if (!field)
        return;
    UI::TextEdit edit(field, [](lv_obj_t* target) { return focus().field == target; });
    switch (input.key) {
        case EditKey::Text:
            edit.insert(input.text.c_str());
            break;
        case EditKey::Paste:
            edit.paste();
            break;
        case EditKey::Backspace:
        case EditKey::Delete: {
            auto range = edit.selection();
            if (range.empty() && input.word) {
                const auto edge = wordEdge(field, input.key == EditKey::Delete);
                const auto cursor = lv_textarea_get_cursor_pos(field);
                range = {std::min(cursor, edge), std::max(cursor, edge)};
            }
            if (!range.empty())
                edit.erase(range);
            else if (input.key == EditKey::Backspace)
                lv_textarea_delete_char(field);
            else
                lv_textarea_delete_char_forward(field);
            break;
        }
        case EditKey::Enter:
            if (lv_textarea_get_one_line(field) || input.word) {
                lv_indev_reset(nullptr, field);
                lv_obj_send_event(target.keyboard, LV_EVENT_READY, nullptr);
                if (lv_obj_is_valid(field))
                    lv_obj_send_event(field, LV_EVENT_READY, nullptr);
            } else {
                edit.insert("\n");
            }
            break;
        case EditKey::Cancel:
            lv_indev_reset(nullptr, field);
            lv_obj_send_event(target.keyboard, LV_EVENT_CANCEL, nullptr);
            if (lv_obj_is_valid(field))
                lv_obj_send_event(field, LV_EVENT_CANCEL, nullptr);
            break;
        case EditKey::SelectAll:
            edit.selectAll();
            break;
        case EditKey::Copy:
        case EditKey::Cut:
            edit.copy(input.key == EditKey::Cut);
            break;
        default:
            move(field, input);
            break;
    }
}

}  // namespace Sim
