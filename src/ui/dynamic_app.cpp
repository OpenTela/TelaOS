#include "ui/dynamic_app.h"
#include "ui/dom.h"
#include "ui/ui_webview.h"
#include "ui/ui_html_internal.h"
#include "core/core.h"
#include "core/state_store.h"
#include "utils/log_config.h"
#include <lvgl.h>
#include <algorithm>

static const char* TAG = "DynamicApp";

DynamicApp::~DynamicApp() {
    if (viewport) {
        UI::Dom::destroy(documentTree);
        return;
    }
    // Clean LVGL widgets FIRST — they reference iconPaths/imagePaths. Only once LVGL started: the
    // simulator destroys its static g_core at exit even where the firmware never ran (an unknown key)
    if (lv_is_initialized()) {
        lv_obj_t* scr = lv_screen_active();
        if (scr) {
            lv_obj_clean(scr);
            lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
        }
    }
    UI::WebView::clear();
    UI::Dom::clear();  // its elements went with the widgets
    // Then all vectors, strings, maps auto-destroyed by default destructors
}

int DynamicApp::findPage(const char* id) const {
    for (int i = 0; i < page_count; i++) {
        if (page_ids[i] == id) return i;
    }
    return INVALID_INDEX;
}

lv_obj_t* DynamicApp::findElement(const char* id) const {
    for (const auto& el : elements) {
        if (el->id == id) return el->obj();
    }
    return nullptr;
}

int DynamicApp::addElement(ElementDesc& d) {
    if (!d.id || !d.id[0]) return INVALID_INDEX;
    
    auto el = P::create<UI::Element>();
    el->id = d.id;
    el->w.handle = d.obj;
    _unique_id(d.obj, d.id);
    el->is_page = d.is_page;
    el->href     = (d.href     && d.href[0])     ? d.href     : "";
    el->onclick  = (d.onclick  && d.onclick[0])  ? d.onclick  : "";
    el->onchange = (d.onchange && d.onchange[0]) ? d.onchange : "";
    el->oninput  = (d.oninput  && d.oninput[0])  ? d.oninput  : "";
    el->bind     = (d.bind     && d.bind[0])     ? d.bind     : "";
    el->itemClick = (d.itemClick && d.itemClick[0]) ? d.itemClick : "";
    el->tpl      = (d.tpl && strchr(d.tpl, '{')) ? d.tpl : "";
    el->classTemplate = (d.classTpl && strchr(d.classTpl, '{')) ? d.classTpl : "";
    
    // Parse visibleBind
    if (d.visibleBind && d.visibleBind[0]) {
        el->visibleBind = extractBindVar(d.visibleBind);
        if (!el->visibleBind.empty()) {
            P::String val = g_core.store().getString(el->visibleBind);
            bool visible = (val == "true" || val == "1");
            if (!visible) lv_obj_add_flag(d.obj, LV_OBJ_FLAG_HIDDEN);
        }
    }

    // Parse disabledBind — same shape as visibleBind but flips LV_STATE_DISABLED.
    // The widget starts life matching the current store value, so a page that
    // opens with atRoot=true immediately shows its "Up" button greyed out.
    if (d.disabledBind && d.disabledBind[0]) {
        el->disabledBind = extractBindVar(d.disabledBind);
        if (!el->disabledBind.empty()) {
            P::String val = g_core.store().getString(el->disabledBind);
            bool disabled = (val == "true" || val == "1");
            if (disabled) lv_obj_add_state(d.obj, LV_STATE_DISABLED);
        }
    }
    
    // Parse bgcolorBind
    if (d.bgcolorBind && d.bgcolorBind[0]) {
        el->bgcolorBind = extractBindVar(d.bgcolorBind);
        LOG_D(Log::UI, "store_element: id=%s bgcolorBind=%s (from %s)", d.id, el->bgcolorBind.c_str(), d.bgcolorBind);
    }
    
    // Parse colorBind
    if (d.colorBind && d.colorBind[0]) {
        el->colorBind = extractBindVar(d.colorBind);
    }
    
    int idx = (int)elements.size();
    elements.push_back(std::move(el));
    
    if (d.zIndex != 0 && idx >= 0) {
        elements[idx]->zIndex = d.zIndex;
    }
    
    // Apply deferred CSS z-index
    if (!deferredZIndex.empty() && d.obj) {
        auto it = deferredZIndex.find(d.obj);
        if (it != deferredZIndex.end()) {
            elements[idx]->zIndex = it->second;
            deferredZIndex.erase(it);
        }
    }
    
    return idx;
}

int DynamicApp::addPage(const char* id, lv_obj_t* obj) {
    ElementDesc d = {};
    d.id = id;
    d.obj = obj;
    d.is_page = true;
    return addElement(d);
}

void DynamicApp::setZIndex(lv_obj_t* handle, int z) {
    for (auto& el : elements) {
        if (el->w.handle == handle || el->parentObj == handle) {
            el->zIndex = z;
            return;
        }
    }
    deferredZIndex[handle] = z;
}

void DynamicApp::forgetInside(lv_obj_t* box) {
    if (!box) return;
    const auto inside = [box](lv_obj_t* o) {
        for (o = o ? lv_obj_get_parent(o) : nullptr; o; o = lv_obj_get_parent(o)) {
            if (o == box) return true;
        }
        return false;
    };
    for (auto& el : elements) {
        if (el && (inside(el->w.handle) || inside(el->parentObj))) {
            el->w.handle = nullptr;
            el->parentObj = nullptr;
        }
    }
}

void DynamicApp::applyZIndex() {
    struct ZEntry { lv_obj_t* obj; int z; };
    P::Array<ZEntry> negatives, positives;
    
    for (const auto& el : elements) {
        if (el->zIndex == 0 || el->is_page) continue;
        lv_obj_t* target = el->parentObj ? el->parentObj : el->w.handle;
        if (!target) continue;
        
        if (el->zIndex < 0) negatives.push_back({target, el->zIndex});
        else                 positives.push_back({target, el->zIndex});
    }
    
    std::sort(negatives.begin(), negatives.end(), [](const ZEntry& a, const ZEntry& b) {
        return a.z > b.z;
    });
    for (auto& e : negatives) lv_obj_move_to_index(e.obj, 0);
    
    std::sort(positives.begin(), positives.end(), [](const ZEntry& a, const ZEntry& b) {
        return a.z < b.z;
    });
    for (auto& e : positives) lv_obj_move_foreground(e.obj);
}
