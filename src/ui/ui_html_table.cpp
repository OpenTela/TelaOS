// HTML auto table layout. LVGL lays out each row independently, so compute
// the shared column boundaries before letting its flex rows place the cells.
#include "ui/ui_html_flow.h"
#include "ui/css_text.h"

#include <algorithm>
#include <string_view>

namespace HtmlFlow {
namespace {

struct Width {
    int32_t minimum = 0;    // widest unbreakable word
    int32_t preferred = 0;  // longest line without wrapping

    void include(Width w) {
        minimum = std::max(minimum, w.minimum);
        preferred = std::max(preferred, w.preferred);
    }
};

int32_t edges(lv_obj_t* o) {
    return lv_obj_get_style_space_left(o, 0) + lv_obj_get_style_space_right(o, 0);
}

int32_t margins(lv_obj_t* o) {
    return lv_obj_get_style_margin_left(o, 0) + lv_obj_get_style_margin_right(o, 0);
}

#ifndef LVGL_MOCK_ENABLED
Width textWidth(lv_obj_t* label, std::string_view text) {
    const lv_font_t* font = lv_obj_get_style_text_font(label, 0);
    const int32_t spacing = lv_obj_get_style_text_letter_space(label, 0);
    const auto pixels = [&](std::string_view s) {
        return lv_text_get_width(s.data(), static_cast<uint32_t>(s.size()), font, spacing);
    };
    Width result;
    while (!text.empty()) {
        const auto end = text.find('\n');
        auto line = text.substr(0, end);
        result.preferred = std::max(result.preferred, pixels(line));
        while (!line.empty()) {
            const auto space = line.find_first_of(" \t");
            result.minimum = std::max(result.minimum, pixels(line.substr(0, space)));
            if (space == std::string_view::npos)
                break;
            line.remove_prefix(space + 1);
        }
        if (end == std::string_view::npos)
            break;
        text.remove_prefix(end + 1);
    }
    return result;
}
#endif

// Measure the source text, never the width assigned on the previous pass.
// In particular, a label filling its cell must still be able to shrink.
Width intrinsic(lv_obj_t* obj) {
#ifndef LVGL_MOCK_ENABLED
    if (lv_obj_check_type(obj, &lv_label_class))
        return textWidth(obj, lv_label_get_text(obj));
#if LV_USE_SPAN
    if (lv_obj_check_type(obj, &lv_spangroup_class)) {
        const int32_t w = lv_spangroup_get_expand_width(obj, LV_COORD_MAX);
        // A link or bold word in a cell is just as unbreakable as plain text.
        const auto text = getText(obj);
        const int32_t minimum = textWidth(obj, text).minimum;
        return {std::min(minimum, w), w};
    }
#endif
#endif
    Width result;
    const auto flow = lv_obj_get_style_flex_flow(obj, 0);
    const bool horizontal = flow == LV_FLEX_FLOW_ROW || flow == LV_FLEX_FLOW_ROW_WRAP;
    const bool row = horizontal && lv_obj_get_style_layout(obj, 0) == LV_LAYOUT_FLEX;
    const uint32_t count = lv_obj_get_child_count(obj);
    for (uint32_t i = 0; i < count; ++i) {
        lv_obj_t* child = lv_obj_get_child(obj, i);
        const bool skip = lv_obj_has_flag(child, LV_OBJ_FLAG_HIDDEN) || lv_obj_has_flag(child, LV_OBJ_FLAG_IGNORE_LAYOUT);
        if (skip)
            continue;
        const int32_t w = lv_obj_get_style_width(child, 0);
        const bool fixed = w > 0 && w != LV_SIZE_CONTENT && !LV_COORD_IS_PCT(w);
        const Width part = fixed ? Width{w, w} : intrinsic(child);
        if (row) {
            // Inline children share a line. Measure all the items, including
            // column gaps and word spacing, before wrapping to the available width.
            const int32_t gap = result.preferred ? lv_obj_get_style_pad_column(obj, 0) : 0;
            const int64_t extra = int64_t(part.preferred) + margins(child) + gap;
            result.preferred = std::clamp<int64_t>(result.preferred + extra, 0, LV_COORD_MAX);
            result.minimum = std::max(result.minimum, part.minimum);
        } else {
            result.include(part);
        }
    }
    const int32_t extra = edges(obj);
    return {result.minimum + extra, result.preferred + extra};
}

struct Column : Width {
    int32_t percent = 0;
    int32_t used = 0;
};

struct Cell {
    lv_obj_t* obj;
    size_t start;
    size_t span;
};

// Split only the deficit of a spanning cell. The internal gaps are part
// of that cell's width and must not also be added to the columns.
void accommodate(Column* columns, size_t span, Width need, int32_t gap) {
    const int32_t inner = gap * static_cast<int32_t>(span - 1);
    for (auto field : {&Width::minimum, &Width::preferred}) {
        int32_t missing = need.*field - inner;
        for (size_t i = 0; i < span; ++i)
            missing -= columns[i].*field;
        for (size_t i = 0; missing > 0 && i < span; ++i) {
            const int32_t add = missing / static_cast<int32_t>(span - i);
            columns[i].*field += add;
            missing -= add;
        }
    }
}

// A 75% column leaves a quarter of the assignable width to the others.
// Find the width at which those other columns could show their full lines.
int32_t preferredWidth(P::Array<Column>& columns) {
    int32_t remaining = 100;
    int64_t other = 0;
    int64_t width = 0;
    for (Column& c : columns) {
        c.percent = std::min(c.percent, remaining);
        remaining -= c.percent;
        if (c.percent > 0) {
            width = std::max(width, static_cast<int64_t>(c.preferred) * 100 / c.percent);
        } else {
            other += c.preferred;
        }
    }
    if (remaining > 0)
        width = std::max(width, other * 100 / remaining);
    else if (other)
        return LV_COORD_MAX;
    return std::min<int64_t>(width, LV_COORD_MAX);
}

int32_t distribute(P::Array<Column>& columns, int32_t room) {
    int32_t minimum = 0;
    for (Column& c : columns) {
        c.used = c.minimum;
        minimum += c.minimum;
    }
    room = std::max(room, minimum);
    int32_t available = room - minimum;
    // Reserve percentages first. If they cannot all fit, reduce their
    // requests proportionally, keeping the minimum of every column.
    const auto share = [&](auto weight, bool expand = false) {
        if (!available)
            return;
        int64_t total = 0;
        for (const Column& c : columns)
            total += weight(c);
        const bool equal = expand && !total;
        if (equal)
            total = columns.size();
        int32_t remaining = expand ? available : std::min<int64_t>(available, total);
        available -= remaining;
        for (Column& c : columns) {
            if (!remaining)
                break;
            const int32_t part = equal ? 1 : weight(c);
            const int32_t add = static_cast<int64_t>(remaining) * part / total;
            c.used += add;
            remaining -= add;
            total -= part;
        }
    };
    share([room](const Column& c) {
        const int32_t target = static_cast<int64_t>(room) * c.percent / 100;
        return std::max<int32_t>(0, target - c.used);
    });
    share([](const Column& c) { return c.percent ? 0 : std::max<int32_t>(0, c.preferred - c.used); });
    // A wide explicit table can have space left even after every line fits.
    // With only percentage columns, scale the shares together. An
    // equal split of the remainder would widen narrow gutters.
    const bool percentages = std::all_of(columns.begin(), columns.end(), [](const Column& c) { return c.percent > 0; });
    share([percentages](const Column& c) {
        return percentages ? c.percent : c.percent ? 0 : c.used;
    }, true);
    return room;
}

bool isRow(lv_obj_t* o) {
    return lv_obj_get_style_layout(o, 0) == LV_LAYOUT_FLEX && lv_obj_get_style_flex_flow(o, 0) == LV_FLEX_FLOW_ROW;
}

bool isCaption(lv_obj_t* obj) {
#if LV_USE_SPAN
    if (lv_obj_check_type(obj, &lv_spangroup_class))
        return true;
#endif
    return lv_obj_check_type(obj, &lv_label_class);
}

void measureCell(const Cell& cell, Column* columns, int32_t gap) {
    Width need = intrinsic(cell.obj);
    const int32_t w = lv_obj_get_style_width(cell.obj, 0);
    const bool percent = LV_COORD_IS_PCT(w);
    if (percent && cell.span == 1) {
        columns->percent = std::max<int32_t>(columns->percent, LV_COORD_GET_PCT(w));
    } else if (w > 0 && w != LV_SIZE_CONTENT && !percent) {
        need.preferred = std::max(need.preferred, w);
    }
    // A block or flex box in place of a cell may have outer margins.
    const int32_t extra = margins(cell.obj);
    need.minimum += extra;
    need.preferred += extra;
    accommodate(columns, cell.span, need, gap);
}

int32_t autoWidth(lv_obj_t* table, int32_t preferred) {
    const int32_t parent = lv_obj_get_content_width(lv_obj_get_parent(table));
    // Auto margins are the result of centering after layout, not a constraint
    // on the next pass. Subtracting them again can make the columns oscillate.
    const int32_t left = lv_obj_has_flag(table, kAutoLeft) ? 0 : lv_obj_get_style_margin_left(table, 0);
    const int32_t right = lv_obj_has_flag(table, kAutoRight) ? 0 : lv_obj_get_style_margin_right(table, 0);
    const int32_t available = parent - left - right;
    const int32_t limit = lv_obj_get_style_max_width(table, 0);
    const int32_t maximum = LV_COORD_IS_PCT(limit)
                                ? static_cast<int64_t>(parent) * LV_COORD_GET_PCT(limit) / 100
                                : limit;
    const int32_t minimum = lv_obj_get_style_min_width(table, 0);
    int32_t width = std::min(preferred, std::min(available, maximum) - edges(table));
    if (!LV_COORD_IS_PCT(minimum))
        width = std::max(width, minimum - edges(table));
    return width;
}

// Measure from the children, independently of the minimum we set last time.
// In particular a row must shrink again after a word moves back to line one.
int64_t cellHeightUnits(lv_obj_t* cell, int32_t& natural) {
    const int32_t h = lv_obj_get_style_height(cell, 0);
    const int32_t requested = h == LV_SIZE_CONTENT || LV_COORD_IS_PCT(h) ? 0 : h;
    const int32_t edges = lv_obj_get_style_space_top(cell, 0) + lv_obj_get_style_space_bottom(cell, 0);
    natural = std::max(requested, edges);
    if (!inFlow(cell))
        return int64_t(natural) * UI::kLineUnits;
    int32_t content = edges;
    const int remainder = flowRemainder(cell);
    const uint32_t count = lv_obj_get_child_count(cell);
    for (uint32_t i = 0; i < count; ++i) {
        lv_obj_t* item = lv_obj_get_child(cell, i);
        const bool positioned = lv_obj_has_flag(item, LV_OBJ_FLAG_IGNORE_LAYOUT) ||
                                lv_obj_has_flag(item, LV_OBJ_FLAG_FLOATING);
        const bool dependent = LV_COORD_IS_PCT(lv_obj_get_style_height(item, 0)) ||
                               lv_obj_get_style_flex_grow(item, 0) > 0;
        const bool skip = positioned || dependent || lv_obj_has_flag(item, LV_OBJ_FLAG_HIDDEN);
        if (skip)
            continue;
        const int32_t height = lv_obj_get_height(item);
        content += height + lv_obj_get_style_margin_top(item, 0) + lv_obj_get_style_margin_bottom(item, 0);
    }
    natural = std::max(requested, content);
    return std::max(int64_t(requested) * UI::kLineUnits, int64_t(content) * UI::kLineUnits + remainder);
}

void alignCells(lv_obj_t* row, int& offset, int32_t bottom) {
    const uint32_t count = lv_obj_get_child_count(row);
    int64_t units = 0;
    int32_t natural = 0;
    for (uint32_t i = 0; i < count; ++i) {
        lv_obj_t* cell = lv_obj_get_child(row, i);
        if (lv_obj_has_flag(cell, LV_OBJ_FLAG_HIDDEN))
            continue;
        int32_t pixels;
        units = std::max(units, cellHeightUnits(cell, pixels));
        natural = std::max(natural, pixels);
    }
    // Snap the shared bottom edge, keeping the remainder for the next row.
    units += offset;
    const int32_t tallest = (units + UI::kLineUnits / 2) / UI::kLineUnits;
    offset = int(units - int64_t(tallest) * UI::kLineUnits);
    // A minimum height can grow a row but cannot shrink its line boxes.
    // Carry a negative correction in the trailing space owned by spaceTableRows.
    bottom += std::min(0, tallest - natural);
    if (lv_obj_get_style_margin_bottom(row, 0) != bottom)
        lv_obj_set_style_margin_bottom(row, bottom, 0);
    for (uint32_t i = 0; i < count; ++i) {
        lv_obj_t* cell = lv_obj_get_child(row, i);
        const int32_t minimum = lv_obj_has_flag(cell, kInlineCell) ? 0 : tallest;
        if (lv_obj_get_style_min_height(cell, 0) != minimum)
            lv_obj_set_style_min_height(cell, minimum, 0);
    }
}

void layoutTable(lv_event_t* e) {
    auto* table = static_cast<lv_obj_t*>(lv_event_get_current_target(e));
    int offset = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
    const int32_t gap = lv_obj_get_style_pad_column(table, 0);
    const uint32_t rows = lv_obj_get_child_count(table);
    P::Array<Column> columns;
    P::Array<Cell> cells;
    int32_t caption = 0;
    for (uint32_t i = 0; i < rows; ++i) {
        lv_obj_t* row = lv_obj_get_child(table, i);
        if (lv_obj_has_flag(row, LV_OBJ_FLAG_HIDDEN))
            continue;
        if (!isRow(row)) {
            if (isCaption(row))
                caption = std::max(caption, intrinsic(row).minimum);
            continue;
        }
        size_t start = 0;
        const uint32_t count = lv_obj_get_child_count(row);
        for (uint32_t j = 0; j < count; ++j) {
            lv_obj_t* cell = lv_obj_get_child(row, j);
            if (lv_obj_has_flag(cell, LV_OBJ_FLAG_HIDDEN))
                continue;
            const size_t span = std::max<int>(1, lv_obj_get_style_flex_grow(cell, 0));
            // Bound scratch space even for a row of many large colspan values.
            if (start + span > 256) {
                lv_obj_set_width(table, lv_pct(100));
                return;
            }
            cells.push_back({cell, start, span});
            start += span;
        }
        if (start > columns.size())
            columns.resize(start);
    }
    if (columns.empty())
        return;
    for (bool spanning : {false, true}) {
        for (const Cell& cell : cells) {
            if ((cell.span > 1) != spanning)
                continue;
            measureCell(cell, &columns[cell.start], gap);
        }
    }
    const int32_t gaps = gap * static_cast<int32_t>(columns.size() + 1);
    const int32_t preferred = std::min<int32_t>(preferredWidth(columns), LV_COORD_MAX - gaps) + gaps;
    const bool automatic = lv_obj_get_style_width(table, 0) == LV_SIZE_CONTENT;
    const int32_t room = automatic ? autoWidth(table, preferred) : lv_obj_get_content_width(table);
    const int32_t width = distribute(columns, std::max(room, caption) - gaps) + gaps;
    for (uint32_t i = 0; i < rows; ++i) {
        lv_obj_t* row = lv_obj_get_child(table, i);
        // Malformed markup can leave other controls directly under a table.
        // Their own layout must be free to set their width.
        if (isRow(row)) {
            lv_obj_set_width(row, width - 2 * gap);
            alignCells(row, offset, i + 1 == rows ? lv_obj_get_style_pad_row(table, 0) : 0);
        } else if (isCaption(row))
            lv_obj_set_width(row, width);
    }
    for (const Cell& cell : cells) {
        int32_t w = gap * static_cast<int32_t>(cell.span - 1);
        for (size_t j = 0; j < cell.span; ++j)
            w += columns[cell.start + j].used;
        w = std::max<int32_t>(0, w - margins(cell.obj));
        // Keep width (the CSS request) and flex-grow (colspan) intact.
        if (lv_obj_get_style_min_width(cell.obj, 0) != w)
            lv_obj_set_style_min_width(cell.obj, w, 0);
        if (lv_obj_get_style_max_width(cell.obj, 0) != w)
            lv_obj_set_style_max_width(cell.obj, w, 0);
    }
}

void cellChanged(lv_event_t* e) {
    auto* cell = static_cast<lv_obj_t*>(lv_event_get_user_data(e));
    lv_obj_t* row = lv_obj_get_parent(cell);
    if (row && lv_obj_get_parent(row))
        lv_obj_mark_layout_as_dirty(lv_obj_get_parent(row));
}

}  // namespace

int32_t shrinkToFit(lv_obj_t* box, int32_t available) {
    const auto width = intrinsic(box);
    return std::max(width.minimum, std::min(width.preferred, available));
}

void sizeTableColumns(lv_obj_t* table, int offset) {
    const uint32_t rows = lv_obj_get_child_count(table);
    // Broken markup can put an inline flow or an orphan cell directly
    // under the table. Such a flow computes its own child widths. Running
    // both layouts on it would keep invalidating each other's results.
    for (uint32_t i = 0; i < rows; ++i) {
        lv_obj_t* row = lv_obj_get_child(table, i);
        if (isRow(row) || isCaption(row))
            continue;
        if (lv_obj_get_style_width(table, 0) == LV_SIZE_CONTENT)
            lv_obj_set_width(table, lv_pct(100));
        return;
    }
    lv_obj_add_event_cb(table, layoutTable, LV_EVENT_LAYOUT_CHANGED, reinterpret_cast<void*>(intptr_t(offset)));
    for (uint32_t i = 0; i < rows; ++i) {
        lv_obj_t* row = lv_obj_get_child(table, i);
        if (!isRow(row))
            continue;
        const uint32_t count = lv_obj_get_child_count(row);
        for (uint32_t j = 0; j < count; ++j) {
            lv_obj_t* cell = lv_obj_get_child(row, j);
            lv_obj_add_event_cb(cell, cellChanged, LV_EVENT_LAYOUT_CHANGED, cell);
        }
    }
}

}  // namespace HtmlFlow
