#pragma once

#include "lvgl.h"
#include "src/misc/lv_text_private.h"
#include "../core/clipboard.h"
#include <algorithm>

namespace UI {

// LVGL expresses selection and cursor positions in characters, while the
// clipboard stores UTF-8 bytes. Only convert at the boundary.
class TextEdit {
public:
    struct Range {
        uint32_t first = 0, last = 0;
        bool empty() const { return first == last; }
    };

    using FocusCheck = bool (*)(lv_obj_t*);
    explicit TextEdit(lv_obj_t* field, FocusCheck focused = nullptr) : field(field), focused(focused) {}

    void enableSelection() {
        if (password())
            return;
        lv_textarea_set_text_selection(field, true);
        auto* label = lv_textarea_get_label(field);
        lv_obj_set_style_bg_color(label, lv_color_hex(0x285bc6), LV_PART_SELECTED);
        lv_obj_set_style_text_color(label, lv_color_white(), LV_PART_SELECTED);
    }

    bool readOnly() const { return lv_obj_has_flag(field, LV_OBJ_FLAG_USER_4); }
    bool password() const { return lv_textarea_get_password_mode(field); }

    Range selection() const {
        auto* label = lv_textarea_get_label(field);
        const auto first = lv_label_get_text_selection_start(label);
        const auto last = lv_label_get_text_selection_end(label);
        const bool none = first == LV_DRAW_LABEL_NO_TXT_SEL || last == LV_DRAW_LABEL_NO_TXT_SEL;
        if (none)
            return {};
        return {std::min(first, last), std::max(first, last)};
    }

    void select(uint32_t anchor, uint32_t cursor) {
        if (anchor == cursor) {
            lv_textarea_clear_selection(field);
            return;
        }
        auto* label = lv_textarea_get_label(field);
        lv_label_set_text_selection_start(label, std::min(anchor, cursor));
        lv_label_set_text_selection_end(label, std::max(anchor, cursor));
    }

    void selectAll() {
        const auto end = lv_text_get_encoded_length(lv_textarea_get_text(field));
        lv_textarea_set_cursor_pos(field, end);
        select(0, end);
    }

    bool copy(bool cut = false) {
        const auto range = selection();
        if (range.empty() || password() || (cut && readOnly()))
            return false;
        const char* text = lv_textarea_get_text(field);
        const auto start = lv_text_encoded_get_byte_id(text, range.first);
        const auto end = lv_text_encoded_get_byte_id(text, range.last);
        const std::string_view selected(text + start, end - start);
        if (!Clipboard::system().writeText(selected))
            return false;
        return !cut || erase(range);
    }

    bool erase(Range range) {
        if (readOnly())
            return false;
        const bool entireField = range.first == 0 && range.last == lv_text_get_encoded_length(lv_textarea_get_text(field));
        if (entireField) {
            lv_textarea_set_text(field, "");
            return active();
        }
        lv_textarea_set_cursor_pos(field, range.last);
        while (lv_textarea_get_cursor_pos(field) > range.first) {
            const auto cursor = lv_textarea_get_cursor_pos(field);
            lv_textarea_delete_char(field);
            // An input handler may have cancelled the edit or removed the field.
            if (!active() || lv_textarea_get_cursor_pos(field) >= cursor)
                return false;
        }
        return true;
    }

    void insert(const char* text) {
        if (readOnly())
            return;
        bool replacing = true;
        for (uint32_t offset = 0; text[offset];) {
            auto code = lv_text_encoded_next(text, &offset);
            if (code == '\r') {
                if (text[offset] == '\n')
                    ++offset;
                code = '\n';
            }
            if (!accepts(code))
                continue;
            if (replacing) {
                const auto range = selection();
                if (!range.empty() && !erase(range))
                    return;
                replacing = false;
            }
            lv_textarea_add_char(field, lv_text_unicode_to_encoded(code));
            if (!active())
                return;
        }
    }

    void paste() {
        if (readOnly())
            return;
        auto text = Clipboard::system().readText();
        const bool constrained = lv_textarea_get_accepted_chars(field) || lv_textarea_get_max_length(field);
        if (constrained || password()) {
            insert(text.c_str());
            return;
        }

        // A paste into an editor is one edit. Rebuilding the bound Markdown
        // preview after every deleted or inserted character is quadratic.
        normalize(text);
        if (text.empty())
            return;
        const auto range = selection();
        if (range.empty()) {
            lv_textarea_add_text(field, text.c_str());
            return;
        }

        const char* value = lv_textarea_get_text(field);
        const auto start = lv_text_encoded_get_byte_id(value, range.first);
        const auto end = lv_text_encoded_get_byte_id(value, range.last);
        const auto cursor = range.first + lv_text_get_encoded_length(text.c_str());
        text.append(value + end);
        text.insert(0, value, start);
        lv_textarea_set_text(field, text.c_str());
        if (active())
            lv_textarea_set_cursor_pos(field, cursor);
    }

private:
    // Preserve UTF-8 bytes and normalize platform line endings in place.
    void normalize(P::String& text) const {
        const bool single = lv_textarea_get_one_line(field);
        size_t out = 0;
        for (size_t i = 0; i < text.size(); ++i) {
            unsigned char ch = text[i];
            if (ch == '\r') {
                if (i + 1 < text.size() && text[i + 1] == '\n')
                    ++i;
                ch = '\n';
            }
            const bool whitespace = !single && (ch == '\n' || ch == '\t');
            if (whitespace || (ch >= 32 && ch != 127))
                text[out++] = ch;
        }
        text.resize(out);
    }

    bool active() const {
        return lv_obj_is_valid(field) && (!focused || focused(field));
    }

    bool accepts(uint32_t code) const {
        if (code < 32 && code != '\n' && code != '\t')
            return false;
        const bool lineBreak = code == '\n' || code == '\t';
        const bool rejected = code == 127 || (lineBreak && lv_textarea_get_one_line(field));
        if (rejected)
            return false;
        const char* accepted = lv_textarea_get_accepted_chars(field);
        if (!accepted)
            return true;
        for (uint32_t i = 0; accepted[i];) {
            if (lv_text_encoded_next(accepted, &i) == code)
                return true;
        }
        return false;
    }

    lv_obj_t* field;
    FocusCheck focused;
};

} // namespace UI
