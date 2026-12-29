#include "ui/ui_html_objects.h"
#include "core/core.h"
#include "ui/dom.h"
#include "ui/ui_html_internal.h"
#include "ui/ui_webview.h"

namespace HtmlFlow {
namespace {
lv_obj_t* current(lv_event_t* e) {
    return static_cast<lv_obj_t*>(lv_event_get_current_target(e));
}

bool isButton(lv_obj_t* o) {
#if defined(LVGL_MOCK_ENABLED)
    return lv_obj_check_type(o, &lv_btn_class);
#else
    return lv_obj_check_type(o, &lv_button_class);
#endif
}

} // namespace

void FlowLayout::track(lv_obj_t* box, lv_event_cb_t onLayout) {
    boxes.insert(box);
    lv_obj_add_event_cb(box, [](lv_event_t* e) {
        static_cast<FlowLayout*>(lv_event_get_user_data(e))->remove(current(e));
    }, LV_EVENT_DELETE, this);
    lv_obj_add_event_cb(box, onLayout, LV_EVENT_LAYOUT_CHANGED, box);
}

void FlowLayout::remove(lv_obj_t* box) {
    boxes.erase(box);
    spacing.erase(box);
    for (auto it = roots.begin(); it != roots.end(); ++it) {
        if (it->second == box) {
            roots.erase(it);
            break;
        }
    }
}

lv_obj_t* FlowLayout::rootOf(lv_obj_t* host) const {
    const auto it = roots.find(host);
    return it == roots.end() ? nullptr : it->second;
}

bool FlowLayout::isRoot(const lv_obj_t* box) const {
    for (const auto& pair : roots) {
        if (pair.second == box)
            return true;
    }
    return false;
}

void FlowLayout::setContent(lv_obj_t* owner, lv_obj_t* body) {
    contents[owner] = body;
    lv_obj_add_event_cb(owner, [](lv_event_t* e) {
        static_cast<FlowLayout*>(lv_event_get_user_data(e))->contents.erase(current(e));
    }, LV_EVENT_DELETE, this);
}

lv_obj_t* FlowLayout::contentOf(lv_obj_t* owner) const {
    const auto it = contents.find(owner);
    return it == contents.end() ? owner : it->second;
}

lv_obj_t* FlowLayout::ownerOf(lv_obj_t* box) const {
    auto* parent = lv_obj_get_parent(box);
    return parent && contentOf(parent) == box ? parent : box;
}

void FlowLayout::clear() {
    boxes.clear();
    roots.clear();
    contents.clear();
    spacing.clear();
}

void FormControls::track(lv_obj_t* box, Toggle toggle) {
    toggles[box] = std::move(toggle);
    lv_obj_add_event_cb(box, [](lv_event_t* e) {
        UI::WebView::Scope scope(e);
        if (!g_core.app().isUpdatingFromBinding())
            static_cast<FormControls*>(lv_event_get_user_data(e))->changed(current(e));
    }, LV_EVENT_VALUE_CHANGED, this);
    lv_obj_add_event_cb(box, [](lv_event_t* e) {
        static_cast<FormControls*>(lv_event_get_user_data(e))->toggles.erase(current(e));
    }, LV_EVENT_DELETE, this);
}

const Toggle* FormControls::toggle(lv_obj_t* box) const {
    const auto it = toggles.find(box);
    return it == toggles.end() ? nullptr : &it->second;
}

void FormControls::selectRadio(lv_obj_t* box, const Toggle& group) {
    for (const auto& [obj, other] : toggles) {
        const bool same = other.viewport == group.viewport && other.name == group.name;
        if (obj != box && other.radio && same)
            lv_obj_clear_state(obj, LV_STATE_CHECKED);
    }
}

bool FormControls::setChecked(lv_obj_t* box, bool checked) {
    const auto* field = toggle(box);
    if (!field && !lv_obj_check_type(box, &lv_switch_class))
        return false;
    if (checked)
        lv_obj_add_state(box, LV_STATE_CHECKED);
    else
        lv_obj_clear_state(box, LV_STATE_CHECKED);
    if (checked && field && field->radio)
        selectRadio(box, *field);
    return true;
}

void FormControls::changed(lv_obj_t* box) {
    const auto* field = toggle(box);
    if (!field)
        return;
    // A binding or script can remove the control during this event.
    const Toggle saved = *field;
    bool checked = lv_obj_has_state(box, LV_STATE_CHECKED);
    if (saved.radio) {
        if (!checked)
            lv_obj_add_state(box, LV_STATE_CHECKED);
        checked = true;
        selectRadio(box, saved);
    }
    if (!saved.bind.empty()) {
        const char* value = checked ? "true" : "false";
        ui_update_bindings(saved.bind.c_str(), value);
        if (g_state_change_handler)
            g_state_change_handler(saved.bind.c_str(), value);
    }
    if (!saved.onchange.empty() && g_onclick_handler)
        g_onclick_handler(saved.onchange.c_str());
}

bool FormControls::isControl(lv_obj_t* obj) const {
    return toggle(obj) || isButton(obj) || lv_obj_check_type(obj, &lv_textarea_class) ||
           lv_obj_check_type(obj, &lv_slider_class) || lv_obj_check_type(obj, &lv_dropdown_class) ||
           lv_obj_check_type(obj, &lv_switch_class);
}

void FormControls::disableChildren(lv_obj_t* container) const {
    for (uint32_t i = 0; i < lv_obj_get_child_count(container); ++i) {
        auto* child = lv_obj_get_child(container, static_cast<int32_t>(i));
        if (isControl(child))
            lv_obj_add_state(child, LV_STATE_DISABLED);
        disableChildren(child);
    }
}

lv_obj_t* FormControls::firstControl(lv_obj_t* container) const {
    for (uint32_t i = 0; i < lv_obj_get_child_count(container); ++i) {
        auto* child = lv_obj_get_child(container, static_cast<int32_t>(i));
        if (isControl(child))
            return child;
        if (auto* inner = firstControl(child))
            return inner;
    }
    return nullptr;
}

void FormControls::link(lv_obj_t* label, const char* id) {
    if (!label || !id || !*id)
        return;
    labelIds[label] = id;
    watchLabel(label);
}

void FormControls::link(lv_obj_t* label, lv_obj_t* control) {
    if (!label || !control)
        return;
    labelTargets[label] = control;
    watchLabel(label);
}

void FormControls::watchLabel(lv_obj_t* label) {
    lv_obj_add_flag(label, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(label, [](lv_event_t* e) {
        UI::WebView::Scope scope(e);
        if (!UI::Dom::defaultPrevented(e))
            static_cast<FormControls*>(lv_event_get_user_data(e))->activateLabel(current(e));
    }, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(label, [](lv_event_t* e) {
        auto* self = static_cast<FormControls*>(lv_event_get_user_data(e));
        self->labelIds.erase(current(e));
        self->labelTargets.erase(current(e));
    }, LV_EVENT_DELETE, this);
}

void FormControls::activateLabel(lv_obj_t* label) {
    const auto id = labelIds.find(label);
    if (id != labelIds.end()) {
        activate(g_core.app().findElement(id->second.c_str()));
        return;
    }
    const auto inner = labelTargets.find(label);
    if (inner != labelTargets.end())
        activate(inner->second);
}

void FormControls::activate(lv_obj_t* target) {
    if (!target || lv_obj_has_state(target, LV_STATE_DISABLED))
        return;
    const auto* field = toggle(target);
    if (field || lv_obj_check_type(target, &lv_switch_class)) {
        const bool radio = field && field->radio;
        if (radio || !lv_obj_has_state(target, LV_STATE_CHECKED))
            lv_obj_add_state(target, LV_STATE_CHECKED);
        else
            lv_obj_remove_state(target, LV_STATE_CHECKED);
        lv_obj_send_event(target, LV_EVENT_VALUE_CHANGED, nullptr);
    } else if (lv_obj_check_type(target, &lv_textarea_class)) {
        lv_obj_send_event(target, LV_EVENT_FOCUSED, nullptr);
    } else if (lv_obj_check_type(target, &lv_dropdown_class)) {
        lv_dropdown_open(target);
    } else {
        lv_obj_send_event(target, LV_EVENT_CLICKED, nullptr);
    }
}

void FormControls::clear() {
    toggles.clear();
    labelIds.clear();
    labelTargets.clear();
}

} // namespace HtmlFlow
