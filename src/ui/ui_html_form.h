#pragma once

#include "lvgl.h"
#include "utils/psram_alloc.h"

namespace UI::HtmlForm {
// Default actions for HTML buttons and single-line fields in a WebView.
void activate(lv_event_t* event);
}

namespace UI::WebView {
void submit(P::String action, P::String data, bool post);
void formError(const char* reason);
}
