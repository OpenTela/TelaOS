#include "ui/ui_html_form.h"
#include "ui/dom.h"
#include "ui/ui_html_internal.h"
#include "ui/ui_webview.h"
#include "utils/string_utils.h"
#include <algorithm>

namespace UI::HtmlForm {
namespace {
using Dom::Node;
using Nodes = P::Array<Node>;
constexpr size_t maxData = 4096;

P::String attribute(Node node, std::string_view name) {
    P::String result;
    Dom::getAttribute(node, name, result);
    return result;
}

Node owner(Node node) {
    P::String id;
    if (Dom::getAttribute(node, "form", id)) {
        const auto form = Dom::getElementById(id);
        return Dom::tagName(form) == "FORM" ? form : 0;
    }
    for (auto p = Dom::parentOf(node); p; p = Dom::parentOf(p)) {
        if (Dom::tagName(p) == "FORM")
            return p;
    }
    return 0;
}

bool disabled(Node node) {
    auto* obj = Dom::objectOf(node);
    if (obj && lv_obj_has_state(obj, LV_STATE_DISABLED))
        return true;
    if (Dom::hasAttribute(node, "disabled"))
        return true;
    for (auto p = Dom::parentOf(node); p; p = Dom::parentOf(p)) {
        const bool blocked = Dom::hasAttribute(p, "disabled") && Dom::tagName(p) == "FIELDSET";
        if (blocked)
            return true;
    }
    return false;
}

P::String controlType(Node node) {
    auto type = StringUtils::toLowerCopy(attribute(node, "type"));
    if (Dom::tagName(node) == "BUTTON")
        return type == "button" || type == "reset" ? type : "submit";
    return type;
}

Nodes controls(Node form) {
    Nodes fields;
    Dom::querySelectorAll(0, "input,button,textarea,select", fields);
    fields.erase(std::remove_if(fields.begin(), fields.end(), [form](Node n) {
        return owner(n) != form;
    }), fields.end());
    return fields;
}

// Enter activates the first submit button, including its click handlers
// and formaction. Without one, only a single text field submits implicitly.
bool implicitClick(const Nodes& fields) {
    unsigned count = 0;
    for (auto node : fields) {
        auto* obj = Dom::objectOf(node);
        if (controlType(node) == "submit") {
            if (obj && !disabled(node))
                lv_obj_send_event(obj, LV_EVENT_CLICKED, nullptr);
            return true;
        }
        const bool input = obj && lv_obj_check_type(obj, &lv_textarea_class) && Dom::tagName(node) == "INPUT";
        if (input)
            ++count;
    }
    return count != 1;
}

// Encode the UTF-8 bytes directly, with HTML line endings and spaces.
bool append(P::String& data, std::string_view text) {
    constexpr std::string_view hex = "0123456789ABCDEF";
    for (size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = text[i];
        const bool plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                           (c >= '0' && c <= '9') || c == '*' || c == '-' || c == '.' || c == '_';
        if (plain)
            data += c;
        else if (c == ' ')
            data += '+';
        else if (c == '\r' || c == '\n') {
            if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n')
                ++i;
            data += "%0D%0A";
        } else {
            data += '%';
            data += hex[c >> 4];
            data += hex[c & 15];
        }
        if (data.size() > maxData)
            return false;
    }
    return true;
}

const char* collect(Node form, Node button, bool post, P::String& data) {
    const bool validate = !Dom::hasAttribute(form, "novalidate") && !Dom::hasAttribute(button, "formnovalidate");
    for (auto node : controls(form)) {
        if (disabled(node))
            continue;
        const auto type = controlType(node);
        const bool skip = type == "button" || type == "reset" || type == "image" ||
                          (type == "submit" && node != button);
        if (skip)
            continue;
        const auto name = attribute(node, "name");
        auto* obj = Dom::objectOf(node);
        P::String value;
        if (type == "checkbox" || type == "radio") {
            if (!obj || !lv_obj_has_state(obj, LV_STATE_CHECKED))
                continue;
            if (!Dom::getAttribute(node, "value", value))
                value = "on";
        } else if (type == "file") {
            return "form-unsupported";
        } else if (obj && lv_obj_check_type(obj, &lv_textarea_class)) {
            if (type == "password" && !post && !name.empty())
                return "form-password";
            value = lv_textarea_get_text(obj);
        } else if (obj && lv_obj_check_type(obj, &lv_dropdown_class)) {
            if (!selectedOptionValue(obj, value))
                continue;
        } else if (obj && lv_obj_check_type(obj, &lv_slider_class)) {
            StringUtils::appendInt(value, lv_slider_get_value(obj));
        } else {
            value = attribute(node, "value");
        }
        const bool required = validate && type != "hidden" && Dom::hasAttribute(node, "required") &&
                              !Dom::hasAttribute(node, "readonly");
        if (required && value.empty())
            return "form-required";
        if (name.empty())
            continue;
        if (!data.empty())
            data += '&';
        if (!append(data, name))
            return "form-too-long";
        data += '=';
        if (!append(data, value) || data.size() > maxData)
            return "form-too-long";
    }
    return nullptr;
}
}  // namespace

void activate(lv_event_t* event) {
    WebView::Scope scope(event);
    if (Dom::defaultPrevented(event))
        return;
    auto* obj = static_cast<lv_obj_t*>(lv_event_get_current_target(event));
    const auto field = Dom::nodeOf(obj);
    const auto form = owner(field);
    if (!form || disabled(field))
        return;
    Node button = field;
    if (lv_event_get_code(event) == LV_EVENT_READY) {
        if (implicitClick(controls(form)))
            return;
        button = 0;
    } else if (controlType(field) != "submit") {
        return;
    }
    if (Dom::submitPrevented(form) || owner(field) != form)
        return;
    auto option = [&](const char* key, const char* overrideKey) {
        P::String value;
        if (!Dom::getAttribute(button, overrideKey, value))
            Dom::getAttribute(form, key, value);
        return value;
    };
    const auto method = StringUtils::toLowerCopy(option("method", "formmethod"));
    const auto encoding = StringUtils::toLowerCopy(option("enctype", "formenctype"));
    const bool post = method == "post";
    const bool unsupported = (!method.empty() && method != "get" && !post) ||
                             (post && !encoding.empty() && encoding != "application/x-www-form-urlencoded");
    if (unsupported) {
        WebView::formError("form-unsupported");
        return;
    }
    P::String data;
    if (const auto* error = collect(form, button, post, data)) {
        WebView::formError(error);
        return;
    }
    WebView::submit(option("action", "formaction"), std::move(data), post);
}
}  // namespace UI::HtmlForm
