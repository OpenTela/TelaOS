#pragma once

#include <lvgl.h>

namespace UI::WebView {

// One live document. Its controls, DOM and scripting context stay in place.
class PageZoom {
public:
    int percent() const { return value; }
    bool set(lv_obj_t* page, int percent);
    void apply(lv_obj_t* tree) const;

private:
    int value = 100;
};

} // namespace UI::WebView
