#pragma once
/**
 * css_values.h — CSS values as the watch reads them: numbers, lengths, colors. What each property
 * takes: docs/CSS.md. A value that does not parse makes its declaration invalid, and the caller
 * leaves it out, as a browser does.
 */

#include "utils/psram_alloc.h"
#include <cstdint>
#include <string_view>

namespace UI {

enum class TextCase : uint8_t;
TextCase cssTextCase(std::string_view value, TextCase previous);
enum class FontFamily : uint8_t;
FontFamily cssFontFamily(std::string_view value, bool* systemMetrics = nullptr);
FontFamily fontShorthandFamily(std::string_view value, bool* systemMetrics = nullptr);
int fontShorthandSize(std::string_view value, float parentPx, float* computed = nullptr);
int fontShorthandWeight(std::string_view value);
int fontShorthandStyle(std::string_view value);

constexpr int kCssRemPx = 16;  // initial font size, also used in media queries

// A number at s[i] (12, -0.5, .5, 1e3); i moves past it
bool cssNumber(std::string_view s, size_t& i, float& v);

// The space-separated parts of a value; parentheses and quotes keep a part whole:
// "4px var(--a, 1px 2px)" has two parts
P::Array<std::string_view> cssParts(std::string_view value);

// The comma-separated items of a value, trimmed; parentheses and quotes keep an item whole:
// "0 1px #000, 0 2px rgba(0, 0, 0, 0.5)" has two items
P::Array<std::string_view> cssList(std::string_view value);

// A length in pixels: a number (px), px, em (em px each), rem, vw and vh (1% of the screen).
// false for anything else, % too: what % is of depends on the property.
bool cssLengthPx(std::string_view text, float em, float& px);
bool cssLength(std::string_view text, float em, int32_t& px);

// A percentage: "50%" → 50
bool cssPercent(std::string_view text, float& v);

// A coordinate: a length, or a percentage of the screen (screen px), as TelaOS x= and y= take it
bool cssCoord(std::string_view text, float em, int32_t screen, int32_t& px);

// A font size in pixels: a length or a percentage, both of the parent's font size (parentPx), as
// font-size takes them; 0 if it does not read or is not positive
int cssFontSize(std::string_view text, float parentPx, float* computed = nullptr);

// A font weight, 1 to 1000: normal 400, bold 700; bolder 700 and lighter 400 — with the two faces
// the watch has, what a browser draws for them whatever the parent's; 0 if it does not read
int cssFontWeight(std::string_view text);

// A font style: normal, or italic (italic, oblique and an angle after it: what a browser draws when
// the font has an italic face and no oblique one); 0 if it does not read
constexpr int kCssNormal = 1;
constexpr int kCssItalic = 2;
int cssFontStyle(std::string_view text);

// A color and its alpha
struct CssColor {
    uint32_t rgb = 0;     // 0xRRGGBB
    uint8_t alpha = 255;  // 0 transparent ... 255 opaque
};

// #RGB, #RGBA, #RRGGBB, #RRGGBBAA, the 148 names, transparent, rgb()/rgba() and hsl()/hsla() with
// commas or spaces (rgb(0 128 255 / 50%)); false for anything else
bool cssColor(std::string_view text, CssColor& out);

}  // namespace UI
