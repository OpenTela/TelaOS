#pragma once

#include "utils/psram_alloc.h"
#include <string_view>

namespace UI::HtmlReader {
// A bounded, script-free reading view for articles too large for full layout.
// Empty if there is no recognisable article.
P::String article(std::string_view html, std::string_view url, bool russian);
}
