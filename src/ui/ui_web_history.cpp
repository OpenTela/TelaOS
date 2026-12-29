#include "ui/ui_web_history.h"
#include "ui/dom.h"
#include "ui/ui_html_flow.h"
#include "utils/string_utils.h"
#include <bitset>

namespace UI::WebView {

// Apply the same exclusions in both directions. A site may reuse a password
// field's id for an ordinary text input, or mark the new input autocomplete=off.
template<class Visitor>
void FormSnapshot::visitFields(Visitor visit) {
    P::Array<Dom::Node> nodes;
    Dom::querySelectorAll(0, "input,textarea,select", nodes);
    for (auto node : nodes) {
        auto* obj = Dom::objectOf(node);
        if (!obj)
            continue;
        Field field;
        Dom::getAttribute(node, "type", field.type);
        StringUtils::toLower(field.type);
        P::String autoComplete;
        Dom::getAttribute(node, "autocomplete", autoComplete);
        StringUtils::toLower(autoComplete);
        if (field.type == "password" || autoComplete == "off")
            continue;
        if (!Dom::getAttribute(node, "id", field.key))
            Dom::getAttribute(node, "name", field.key);
        field.type += Dom::tagName(node);
        if (!visit(obj, field))
            break;
    }
}

bool FormSnapshot::Field::read(lv_obj_t* obj) {
    if (lv_obj_check_type(obj, &lv_textarea_class)) {
        const std::string_view input(lv_textarea_get_text(obj));
        if (input.size() > 4096)
            return false;
        text = P::String(input);
    } else if (lv_obj_check_type(obj, &lv_dropdown_class)) {
        value = lv_dropdown_get_selected(obj);
    } else if (lv_obj_check_type(obj, &lv_slider_class)) {
        value = lv_slider_get_value(obj);
    } else {
        value = lv_obj_has_state(obj, LV_STATE_CHECKED);
    }
    return true;
}

void FormSnapshot::Field::apply(lv_obj_t* obj) const {
    if (lv_obj_check_type(obj, &lv_textarea_class))
        lv_textarea_set_text(obj, text.c_str());
    else if (lv_obj_check_type(obj, &lv_dropdown_class))
        lv_dropdown_set_selected(obj, value);
    else if (lv_obj_check_type(obj, &lv_slider_class))
        lv_slider_set_value(obj, value, LV_ANIM_OFF);
    else
        HtmlFlow::setChecked(obj, value != 0);
}

void FormSnapshot::capture() {
    clear();
    size_t bytes = 0;
    visitFields([&](lv_obj_t* obj, Field& field) {
        if (!field.read(obj))
            return true;
        bytes += field.key.size() + field.type.size() + field.text.size();
        if (bytes > 8192)
            return false;
        fields.push_back(std::move(field));
        return fields.size() < maxFields;
    });
}

void FormSnapshot::restore() const {
    // Match repeated names by occurrence. Each saved field applies only once.
    std::bitset<maxFields> used;
    visitFields([&](lv_obj_t* obj, const Field& field) {
        for (size_t i = 0; i < fields.size(); ++i) {
            const auto& saved = fields[i];
            const bool match = saved.key == field.key && saved.type == field.type;
            if (used[i] || !match)
                continue;
            used[i] = true;
            saved.apply(obj);
            break;
        }
        return true;
    });
}

} // namespace UI::WebView
