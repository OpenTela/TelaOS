#pragma once

#include <lvgl.h>
#include "utils/psram_alloc.h"
#include <unordered_map>
#include <unordered_set>

namespace HtmlFlow {

// The containers and their nodes must both use PSRAM.
using FlowBoxes = std::unordered_set<lv_obj_t*, std::hash<lv_obj_t*>, std::equal_to<lv_obj_t*>, P::Allocator<lv_obj_t*>>;
template<class T>
using ObjectMap = std::unordered_map<lv_obj_t*, T, std::hash<lv_obj_t*>, std::equal_to<lv_obj_t*>,
                                     P::Allocator<std::pair<lv_obj_t* const, T>>>;

struct Margin {
    int16_t own[2] = {0, 0};  // above, below: the page's CSS, or else a browser's
    uint8_t ua[2] = {0, 0};   // a browser's, in hundredths of the font size
    int8_t fraction[2] = {};  // subpixel part of the default margins, in 1/64 px
    int16_t leadingTop = 0;
    int16_t leading = 0;      // extra line space already included in the text's padding
    float em = 0;             // a heading's computed size, 0 for the object's font
    // Keep this record small. Every child has one, even on pages with no floats.
    int16_t floatLeft = 0;
    bool savedLeft : 1;
    bool text : 1;
    bool adjustedSpace : 1;
    bool besideFloat : 1;
    bool defaultTop : 1;
    bool keep : 1;  // A line or TelaOS widget keeps its own margins without collapsing them.

    Margin() : savedLeft(false), text(false), adjustedSpace(false), besideFloat(false), defaultTop(false), keep(false) {}
};

struct BoxMargins {
    int remainder = 0;  // part of the content height still pending at the last edge
    P::Map<const lv_obj_t*, Margin> kids;  // its children's own margins
    int16_t in[2] = {0, 0};        // its first child's margin above, its last child's below...
    bool out[2] = {false, false};  // ...come out of it: no padding or border in their way
    bool floatedItems = false;    // the row represents only out-of-flow floats
    bool list = false;             // a list's box: a list in it has no margins
    bool quirksBody = false;
    bool defaultTop = false;
};

// LVGL may draw, lay out or delete objects outside a WebView scope. Index
// their state by the actual object, independent of the currently active app.
class FlowLayout {
public:
    bool contains(lv_obj_t* box) const { return boxes.count(box) != 0; }
    void track(lv_obj_t* box, lv_event_cb_t onLayout);
    void setRoot(lv_obj_t* host, lv_obj_t* root) { roots[host] = root; }
    lv_obj_t* rootOf(lv_obj_t* host) const;
    bool isRoot(const lv_obj_t* box) const;

    // A list item has a separate body, a dialog has a window inside its backdrop.
    void setContent(lv_obj_t* owner, lv_obj_t* body);
    lv_obj_t* contentOf(lv_obj_t* owner) const;
    lv_obj_t* ownerOf(lv_obj_t* box) const;

    BoxMargins& margins(lv_obj_t* box) { return spacing[box]; }
    const BoxMargins* findMargins(const lv_obj_t* box) const {
        const auto it = spacing.find(box);
        return it == spacing.end() ? nullptr : &it->second;
    }
    void clear();

private:
    FlowBoxes boxes;
    ObjectMap<lv_obj_t*> roots, contents;
    P::Map<const lv_obj_t*, BoxMargins> spacing;
    void remove(lv_obj_t* box);
};

struct Toggle {  // checkbox / radio
    lv_obj_t* viewport = nullptr;
    P::String bind;
    P::String onchange;
    P::String name;  // radio group
    bool radio = false;
};

class FormControls {
public:
    void track(lv_obj_t* box, Toggle toggle);
    const Toggle* toggle(lv_obj_t* box) const;
    bool setChecked(lv_obj_t* box, bool checked);
    void link(lv_obj_t* label, const char* id);
    void link(lv_obj_t* label, lv_obj_t* control);
    void disableChildren(lv_obj_t* container) const;
    lv_obj_t* firstControl(lv_obj_t* container) const;
    void clear();

private:
    ObjectMap<Toggle> toggles;
    ObjectMap<P::String> labelIds;
    ObjectMap<lv_obj_t*> labelTargets;

    bool isControl(lv_obj_t* obj) const;
    void selectRadio(lv_obj_t* box, const Toggle& group);
    void changed(lv_obj_t* box);
    void watchLabel(lv_obj_t* label);
    void activateLabel(lv_obj_t* label);
    void activate(lv_obj_t* target);
};

} // namespace HtmlFlow
