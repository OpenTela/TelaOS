#pragma once
/**
 * css_layout.h — where CSS puts an element: flex containers and items (display: flex,
 * flex-direction, flex-wrap, justify-content, align-items, align-content, flex-grow), position
 * with left/top/right/bottom, and visibility. What maps to what: docs/CSS.md.
 */

#include "lvgl.h"
#include "ui/css_parser.h"

namespace UI {

// LVGL uses flex internally for ordinary HTML blocks as well as real flex containers.
enum class CssLayout { Native, Block, Flex };
bool cssFlexContainer(lv_obj_t* o);
bool cssMiddle(lv_obj_t* o);
bool cssInlineLink(lv_obj_t* o);
bool cssInlineBlock(lv_obj_t* o);
bool cssFloated(lv_obj_t* o);
bool cssAutoFloat(lv_obj_t* o);
void markMiddle(lv_obj_t* o);
bool cssPositioned(lv_obj_t* o);
void alignAbsolute(lv_obj_t* o);

// The layout properties among an element's winning declarations (cascade order); em is its font size
void applyCssLayout(lv_obj_t* o, const P::Array<CssDecl>& decls, float em, CssLayout layout, bool link = false);

}  // namespace UI
