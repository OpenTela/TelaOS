#include "ui/ui_web_zoom.h"
#include "ui/css_text.h"
#include "ui/css_undo.h"
#include "ui/ui_html_flow.h"
#include "utils/font.h"
#include <algorithm>
#include <cmath>

namespace UI::WebView {
#ifndef LVGL_MOCK_ENABLED
namespace {

// Only absolute lengths change. Percentages, flex and content sizes are
// resolved by the original layout, against the new fonts and child sizes.
constexpr lv_style_prop_t lengths[] = {
    LV_STYLE_WIDTH, LV_STYLE_HEIGHT, LV_STYLE_MIN_WIDTH, LV_STYLE_MAX_WIDTH,
    LV_STYLE_MIN_HEIGHT, LV_STYLE_MAX_HEIGHT, LV_STYLE_X, LV_STYLE_Y,
    LV_STYLE_PAD_LEFT, LV_STYLE_PAD_RIGHT, LV_STYLE_PAD_TOP, LV_STYLE_PAD_BOTTOM,
    LV_STYLE_PAD_COLUMN, LV_STYLE_PAD_ROW, LV_STYLE_MARGIN_LEFT, LV_STYLE_MARGIN_RIGHT,
    LV_STYLE_MARGIN_TOP, LV_STYLE_MARGIN_BOTTOM, LV_STYLE_BORDER_WIDTH, LV_STYLE_RADIUS,
    LV_STYLE_TEXT_LETTER_SPACE, LV_STYLE_TEXT_LINE_SPACE, LV_STYLE_TRANSLATE_X, LV_STYLE_TRANSLATE_Y
};

int scaled(int px, int percent) {
    return static_cast<int>(std::lround(double(px) * percent / 100));
}

const lv_font_t* scaledFont(const lv_font_t* font, int percent) {
    const int size = scaled(Font::sizeOf(font), percent);
    auto* face = Font::get(size, Font::isBold(font), Font::isItalic(font), Font::familyOf(font));
    return Font::styled(face, font);
}

// The undo data lives exactly as long as the affected object. A script may
// remove a subtree or override a style between zoom steps.
class OriginalStyle {
public:
    static void restore(lv_obj_t* object) {
        const auto count = lv_obj_get_event_count(object);
        for (uint32_t i = 0; i < count; ++i) {
            auto* event = lv_obj_get_event_dsc(object, i);
            if (!event || lv_event_dsc_get_cb(event) != removed)
                continue;
            P::Ptr<OriginalStyle> original(static_cast<OriginalStyle*>(lv_event_dsc_get_user_data(event)));
            lv_obj_remove_event_cb_with_user_data(object, removed, original.get());
            original->undo(object);
            return;
        }
    }

    static void resize(lv_obj_t* object, int percent) {
        OriginalStyle original;
        original.changes.begin(object);
        original.image = lv_obj_has_class(object, &lv_image_class) && lv_image_get_src(object);
        if (original.image) {
            original.align = lv_image_get_inner_align(object);
            lv_image_set_inner_align(object, LV_IMAGE_ALIGN_CENTER);
        }
        for (auto property : lengths) {
            lv_style_value_t v{};
            const auto result = lv_obj_get_local_style_prop(object, property, &v, 0);
            const bool natural = result != LV_STYLE_RES_FOUND || v.num == LV_SIZE_CONTENT;
            if (natural && original.image && property == LV_STYLE_WIDTH)
                v.num = lv_obj_get_width(object);
            else if (natural && original.image && property == LV_STYLE_HEIGHT)
                v.num = lv_obj_get_height(object);
            else if (natural || !LV_COORD_IS_PX(v.num))
                continue;
            if (!v.num || HtmlFlow::isLineAdjustment(object, property))
                continue;
            const int next = scaled(v.num, percent);
            if (next != v.num) {
                v.num = next;
                lv_obj_set_local_style_prop(object, property, v, 0);
            }
        }
        lv_style_value_t v{};
        const auto font = lv_obj_get_local_style_prop(object, LV_STYLE_TEXT_FONT, &v, 0);
        if (font == LV_STYLE_RES_FOUND && v.ptr)
            lv_obj_set_style_text_font(object, scaledFont(static_cast<const lv_font_t*>(v.ptr), percent), 0);
        zoomTextMetrics(object, percent);
#if LV_USE_SPAN
        if (lv_obj_check_type(object, &lv_spangroup_class))
            original.resizeSpans(object, percent);
#endif
        original.changes.end(object);
        const bool changed = original.image || !original.changes.empty() || !original.spans.empty();
        if (!changed)
            return;
        auto stored = P::create<OriginalStyle>(std::move(original));
        if (!stored) {
            original.undo(object);
            return;
        }
        const bool attached = lv_obj_add_event_cb(object, removed, LV_EVENT_DELETE, stored.get());
        if (attached)
            stored.release();
        else
            stored->undo(object);
    }

private:
    struct SpanFont {
        uint32_t index;
        const lv_font_t* before;
        const lv_font_t* after;
    };
    P::Array<SpanFont> spans;
    CssUndo changes;
    bool image = false;
    lv_image_align_t align{};

    void undo(lv_obj_t* object) const {
        CssUndo overridden;
        changes.undo(object, overridden);
        if (image) {
            lv_image_set_inner_align(object, LV_IMAGE_ALIGN_CENTER);
            lv_image_set_scale(object, LV_SCALE_NONE);
            lv_image_set_inner_align(object, align);
        }
#if LV_USE_SPAN
        if (!spans.empty())
            restoreSpans(object);
#endif
    }

    static void removed(lv_event_t* event) {
        P::Ptr<OriginalStyle> original(static_cast<OriginalStyle*>(lv_event_get_user_data(event)));
    }
#if LV_USE_SPAN
    void resizeSpans(lv_obj_t* group, int percent) {
        const auto count = lv_spangroup_get_span_count(group);
        for (uint32_t i = 0; i < count; ++i) {
            auto* style = lv_span_get_style(lv_spangroup_get_child(group, i));
            lv_style_value_t v{};
            const auto found = lv_style_get_prop(style, LV_STYLE_TEXT_FONT, &v);
            if (found != LV_STYLE_RES_FOUND || !v.ptr)
                continue;
            auto* before = static_cast<const lv_font_t*>(v.ptr);
            auto* after = scaledFont(before, percent);
            spans.push_back({i, before, after});
            lv_style_set_text_font(style, after);
        }
        lv_spangroup_refr_mode(group);
    }

    void restoreSpans(lv_obj_t* group) const {
        for (const auto& font : spans) {
            if (font.index >= lv_spangroup_get_span_count(group))
                continue;
            auto* style = lv_span_get_style(lv_spangroup_get_child(group, font.index));
            lv_style_value_t v{};
            const auto found = lv_style_get_prop(style, LV_STYLE_TEXT_FONT, &v);
            if (found == LV_STYLE_RES_FOUND && v.ptr == font.after)
                lv_style_set_text_font(style, font.before);
        }
        lv_spangroup_refr_mode(group);
    }
#endif
};

// A text line near the top is a better reading position than a fraction
// of document height when words wrap to a different number of lines.
struct ReadingPosition {
    lv_obj_t* line = nullptr;
    int y = 0;
    static int topOf(lv_obj_t* object) {
        lv_area_t box;
        lv_obj_get_coords(object, &box);
        return box.y1;
    }
    void capture(lv_obj_t* page) {
        if (lv_obj_get_scroll_y(page) <= 0)
            return;
        lv_obj_tree_walk(page, [](lv_obj_t* object, void* data) {
            const bool label = lv_obj_check_type(object, &lv_label_class);
            if (!label || !lv_obj_is_visible(object))
                return LV_OBJ_TREE_WALK_NEXT;
            auto& position = *static_cast<ReadingPosition*>(data);
            position.line = object;
            position.y = topOf(object);
            return LV_OBJ_TREE_WALK_END;
        }, this);
    }
};
} // namespace
#endif

void PageZoom::apply(lv_obj_t* tree) const {
#ifndef LVGL_MOCK_ENABLED
    if (!tree)
        return;
    lv_obj_tree_walk(tree, [](lv_obj_t* object, void*) {
        OriginalStyle::restore(object);
        return LV_OBJ_TREE_WALK_NEXT;
    }, nullptr);
    lv_obj_update_layout(tree);
    int percent = value;
    if (percent != 100) {
        lv_obj_tree_walk(tree, [](lv_obj_t* object, void* data) {
            OriginalStyle::resize(object, *static_cast<int*>(data));
            return LV_OBJ_TREE_WALK_NEXT;
        }, &percent);
        lv_obj_update_layout(tree);
    }
    // LVGL derives the texture scale only when alignment changes, using the
    // current box. Wait for flex and percentage lengths to settle first.
    lv_obj_tree_walk(tree, [](lv_obj_t* object, void* data) {
        const bool skipObject = !lv_obj_has_class(object, &lv_image_class) || !lv_image_get_src(object);
        if (skipObject)
            return LV_OBJ_TREE_WALK_NEXT;
        const bool stretch = lv_image_get_inner_align(object) == LV_IMAGE_ALIGN_STRETCH;
        if (stretch || *static_cast<int*>(data) != 100) {
            lv_image_set_inner_align(object, LV_IMAGE_ALIGN_CENTER);
            lv_image_set_inner_align(object, LV_IMAGE_ALIGN_STRETCH);
        }
        return LV_OBJ_TREE_WALK_NEXT;
    }, &percent);
#else
    (void)tree;
#endif
}

bool PageZoom::set(lv_obj_t* page, int percent) {
    if (percent < 75 || percent > 200)
        return false;
    if (value == percent)
        return true;
    value = percent;
#ifndef LVGL_MOCK_ENABLED
    if (page) {
        lv_obj_update_layout(page);
        ReadingPosition position;
        position.capture(page);
        apply(page);
        lv_obj_update_layout(page);
        if (position.line) {
            const int top = ReadingPosition::topOf(position.line);
            const int scroll = lv_obj_get_scroll_y(page) + top - position.y;
            lv_obj_scroll_to_y(page, scroll, LV_ANIM_OFF);
        }
    }
#else
    (void)page;
#endif
    return true;
}

} // namespace UI::WebView
