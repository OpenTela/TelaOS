/**
 * css_values.cpp — see css_values.h
 */
#include "ui/css_values.h"
#include "ui/css_colors.h"
#include "ui/css_parser.h"
#include "utils/font.h"
#include <cctype>
#include "ui/ui_webview.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace UI {

namespace {

constexpr bool isDigit(char c) { return c >= '0' && c <= '9'; }
constexpr bool isAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
constexpr bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
constexpr char lowerAscii(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool equalsNoCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (lowerAscii(a[i]) != lowerAscii(b[i])) return false;
    }
    return true;
}

std::string_view trimmed(std::string_view s) {
    while (!s.empty() && isSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && isSpace(s.back())) s.remove_suffix(1);
    return s;
}

int hexDigit(char c) {
    if (isDigit(c)) return c - '0';
    c = lowerAscii(c);
    return (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
}

uint8_t clampByte(float v) {
    if (!(v > 0)) return 0;  // NaN too
    if (v >= 255) return 255;
    return static_cast<uint8_t>(v + 0.5f);
}

// RGB, RGBA, RRGGBB, RRGGBBAA (after the '#')
bool hexColor(std::string_view h, CssColor& out) {
    if (h.size() != 3 && h.size() != 4 && h.size() != 6 && h.size() != 8) return false;
    std::array<uint32_t, 8> d{};
    for (size_t i = 0; i < h.size(); ++i) {
        const int v = hexDigit(h[i]);
        if (v < 0) return false;
        d[i] = static_cast<uint32_t>(v);
    }
    if (h.size() <= 4) {  // #abc is #aabbcc
        out.rgb = (d[0] * 17) << 16 | (d[1] * 17) << 8 | d[2] * 17;
        out.alpha = h.size() == 4 ? static_cast<uint8_t>(d[3] * 17) : 255;
    } else {
        out.rgb = (d[0] << 4 | d[1]) << 16 | (d[2] << 4 | d[3]) << 8 | (d[4] << 4 | d[5]);
        out.alpha = h.size() == 8 ? static_cast<uint8_t>(d[6] << 4 | d[7]) : 255;
    }
    return true;
}

struct Component {  // one argument of rgb()/hsl(): 255, 50%, 120deg, none
    float value = 0;
    std::string_view unit;
    bool none = false;
};

// The arguments of rgb()/hsl(): with commas (1, 2, 3, 0.5) or spaces (1 2 3 / 0.5). The alpha, if
// there is one, is the 4th.
bool readComponents(std::string_view args, std::array<Component, 4>& c, size_t& count) {
    const bool commas = args.find(',') != std::string_view::npos;
    bool slash = false;
    bool needMore = true;  // at the start and after a comma or '/'
    count = 0;
    size_t i = 0;
    while (true) {
        while (i < args.size() && isSpace(args[i])) ++i;
        if (i >= args.size()) break;
        if (!commas && args[i] == '/') {
            if (slash || count != 3) return false;
            slash = true;
            needMore = true;
            ++i;
            continue;
        }
        if (count == 4 || (commas && !needMore)) return false;
        Component& k = c[count];
        if (!commas && i + 4 <= args.size() && equalsNoCase(args.substr(i, 4), "none")) {
            k.none = true;
            i += 4;
        } else {
            if (!cssNumber(args, i, k.value)) return false;
            const size_t us = i;
            while (i < args.size() && (isAlpha(args[i]) || args[i] == '%')) ++i;
            k.unit = args.substr(us, i - us);
        }
        ++count;
        needMore = false;
        while (i < args.size() && isSpace(args[i])) ++i;
        if (commas && i < args.size()) {
            if (args[i] != ',') return false;
            needMore = true;
            ++i;
        }
    }
    if (needMore) return false;              // "1, 2, 3," or "1 2 3 /"
    if (!commas && count == 4 && !slash) return false;  // the alpha comes after '/'
    return count == 3 || count == 4;
}

bool alphaOf(const Component& k, uint8_t& alpha) {
    if (k.none) {
        alpha = 0;
        return true;
    }
    if (k.unit.empty()) alpha = clampByte(k.value * 255);
    else if (k.unit == "%") alpha = clampByte(k.value * 2.55f);
    else return false;
    return true;
}

bool degrees(const Component& angle, float& h) {
    h = angle.none ? 0 : angle.value;
    const auto unit = angle.unit;
    if (equalsNoCase(unit, "turn"))
        h *= 360;
    else if (equalsNoCase(unit, "rad"))
        h *= 57.29578f;
    else if (equalsNoCase(unit, "grad"))
        h *= .9f;
    else if (!unit.empty() && !equalsNoCase(unit, "deg"))
        return false;
    return std::isfinite(h);
}

// CSS Color 4: polar OKLCH to Oklab, then linear sRGB and its transfer
// function. Clip to the display gamut before the final byte conversion.
bool oklch(const std::array<Component, 4>& c, std::array<float, 3>& rgb) {
    for (size_t i = 0; i < 2; ++i) {
        if (!c[i].unit.empty() && c[i].unit != "%")
            return false;
        if (!std::isfinite(c[i].value))
            return false;
    }
    float hue;
    if (!degrees(c[2], hue))
        return false;
    const float light = std::clamp(c[0].value * (c[0].unit.empty() ? 1.f : .01f), 0.f, 1.f);
    const float chroma = std::max(0.f, c[1].value * (c[1].unit.empty() ? 1.f : .004f));
    const float angle = std::fmod(hue, 360.f) * .01745329252f;
    const float a = chroma * std::cos(angle), b = chroma * std::sin(angle);
    const auto cube = [](float x) { return x * x * x; };
    const float l = cube(light + .39633778f * a + .21580376f * b);
    const float m = cube(light - .10556135f * a - .06385417f * b);
    const float s = cube(light - .08948418f * a - 1.29148555f * b);
    rgb = {4.07674166f*l - 3.30771159f*m + .23096993f*s,
           -1.268438f*l + 2.6097574f*m - .3413194f*s,
           -.00419609f*l - .70341861f*m + 1.7076147f*s};
    for (auto& v : rgb) {
        if (!std::isfinite(v))
            return false;
        v = std::clamp(v, 0.f, 1.f);
        v = 255 * (v <= .0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.f / 2.4f) - .055f);
    }
    return true;
}

bool functionColor(std::string_view name, std::string_view args, CssColor& out) {
    const bool rgb = equalsNoCase(name, "rgb") || equalsNoCase(name, "rgba");
    const bool hsl = equalsNoCase(name, "hsl") || equalsNoCase(name, "hsla");
    const bool polar = equalsNoCase(name, "oklch");
    if (!rgb && !hsl && !polar)
        return false;
    if (polar && args.find(',') != std::string_view::npos)
        return false;
    std::array<Component, 4> c{};
    size_t count = 0;
    if (!readComponents(args, c, count)) return false;
    uint8_t alpha = 255;
    if (count == 4 && !alphaOf(c[3], alpha)) return false;
    std::array<float, 3> v{};  // 0..255
    if (polar) {
        if (!oklch(c, v))
            return false;
    } else if (rgb) {
        for (size_t k = 0; k < 3; ++k) {
            if (c[k].none) v[k] = 0;
            else if (c[k].unit.empty()) v[k] = c[k].value;
            else if (c[k].unit == "%") v[k] = c[k].value * 2.55f;
            else return false;
        }
    } else {
        float h;
        if (!degrees(c[0], h))
            return false;
        std::array<float, 2> sl{};  // 0..1
        for (size_t k = 1; k < 3; ++k) {
            if (!c[k].none && !c[k].unit.empty() && c[k].unit != "%") return false;
            sl[k - 1] = c[k].none ? 0 : std::min(std::max(c[k].value / 100, 0.0f), 1.0f);
        }
        h = std::fmod(h, 360.0f);
        if (h < 0) h += 360;
        const float s = sl[0], l = sl[1];
        const float a = s * std::min(l, 1 - l);
        const std::array<int, 3> n{0, 8, 4};  // CSS Color 4: hsl to rgb
        for (size_t k = 0; k < 3; ++k) {
            const float kk = std::fmod(n[k] + h / 30, 12.0f);
            v[k] = 255 * (l - a * std::max(-1.0f, std::min({kk - 3, 9 - kk, 1.0f})));
        }
    }
    out.rgb = static_cast<uint32_t>(clampByte(v[0])) << 16 | static_cast<uint32_t>(clampByte(v[1])) << 8 |
              clampByte(v[2]);
    out.alpha = alpha;
    return true;
}

}  // namespace

bool cssNumber(std::string_view s, size_t& i, float& v) {
    size_t j = i;
    bool neg = false;
    if (j < s.size() && (s[j] == '+' || s[j] == '-')) neg = s[j++] == '-';
    double val = 0;
    bool digits = false;
    while (j < s.size() && isDigit(s[j])) {
        val = val * 10 + (s[j++] - '0');
        digits = true;
    }
    if (j + 1 < s.size() && s[j] == '.' && isDigit(s[j + 1])) {
        ++j;
        double scale = 0.1;
        while (j < s.size() && isDigit(s[j])) {
            val += (s[j++] - '0') * scale;
            scale /= 10;
        }
        digits = true;
    }
    if (!digits) return false;
    if (j < s.size() && (s[j] == 'e' || s[j] == 'E')) {  // 1e3; the e of 1em is a unit
        size_t k = j + 1;
        bool eneg = false;
        if (k < s.size() && (s[k] == '+' || s[k] == '-')) eneg = s[k++] == '-';
        if (k < s.size() && isDigit(s[k])) {
            int e = 0;
            while (k < s.size() && isDigit(s[k])) e = std::min(e * 10 + (s[k++] - '0'), 99);
            val *= std::pow(10.0, eneg ? -e : e);
            j = k;
        }
    }
    v = static_cast<float>(neg ? -val : val);
    i = j;
    return true;
}

P::Array<std::string_view> cssParts(std::string_view value) {
    P::Array<std::string_view> parts;
    const size_t n = value.size();
    size_t i = 0;
    while (i < n) {
        while (i < n && isSpace(value[i])) ++i;
        if (i >= n) break;
        const size_t start = i;
        int depth = 0;
        char quote = 0;
        for (; i < n; ++i) {
            const char c = value[i];
            if (quote) {
                if (c == quote) quote = 0;
            } else if (c == '"' || c == '\'') {
                quote = c;
            } else if (c == '(') {
                ++depth;
            } else if (c == ')') {
                if (depth > 0) --depth;
            } else if (depth == 0 && isSpace(c)) {
                break;
            }
        }
        parts.push_back(value.substr(start, i - start));
    }
    return parts;
}

P::Array<std::string_view> cssList(std::string_view value) {
    P::Array<std::string_view> items;
    size_t start = 0;
    int depth = 0;
    char quote = 0;
    for (size_t i = 0; i <= value.size(); ++i) {
        const char c = i < value.size() ? value[i] : ',';
        if (quote) {
            if (c == quote) quote = 0;
            if (i < value.size()) continue;
        }
        if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '(') {
            ++depth;
        } else if (c == ')') {
            if (depth > 0) --depth;
        } else if (c == ',' && (depth == 0 || i == value.size())) {
            items.push_back(trimmed(value.substr(start, i - start)));
            start = i + 1;
        }
    }
    return items;
}

namespace {
bool lengthUnit(float v, std::string_view unit, float em, float& px) {
    float out = 0;
    if (unit.empty() || equalsNoCase(unit, "px")) out = v;
    else if (equalsNoCase(unit, "em")) out = v * em;
    else if (equalsNoCase(unit, "ex"))
        out = v * em * 0.5f;
    else if (equalsNoCase(unit, "pt"))
        out = v * (96.f / 72.f);
    else if (equalsNoCase(unit, "rem"))
        out = v * Css::instance().rootFontPx();
    else if (equalsNoCase(unit, "vw"))
        out = v * WebView::width() / 100.0f;
    else if (equalsNoCase(unit, "vh"))
        out = v * WebView::height() / 100.0f;
    else return false;
    px = out;
    return true;
}

// Reduce products before sums. A bounded stack keeps nested CSS off the
// application's call stack. A percentage requires a known reference size.
struct Term {
    float value = 0;
    bool length = false;
};

struct Expression {
    Term sum, product;
    char add = 0, mul = 0;

    bool push(Term t, char op) {
        if (mul == '*') {
            if (product.length && t.length)
                return false;
            product = {product.value * t.value, product.length || t.length};
        } else if (mul == '/') {
            if (t.length || t.value == 0)
                return false;
            product.value /= t.value;
        } else {
            product = t;
        }
        if (op == '*' || op == '/') {
            mul = op;
            return true;
        }
        mul = 0;
        if (add && sum.length != product.length)
            return false;
        sum.length = product.length;
        sum.value += add == '-' ? -product.value : product.value;
        add = op;
        return std::isfinite(sum.value);
    }
};

bool calculate(std::string_view s, float em, float basis, float& px) {
    std::array<Expression, 8> stack;
    size_t level = 0, i = 5;
    Term term;
    while (i < s.size()) {
        while (i < s.size() && isSpace(s[i]))
            ++i;
        const bool nested = equalsNoCase(s.substr(i, 5), "calc(");
        if (nested || s.substr(i, 1) == "(") {
            if (++level == stack.size())
                return false;
            stack[level] = {};
            i += nested ? 5 : 1;
            continue;
        }
        if (!cssNumber(s, i, term.value))
            return false;
        const size_t start = i;
        while (i < s.size() && isAlpha(s[i]))
            ++i;
        term.length = i != start;
        if (term.length) {
            const bool invalidUnit = !lengthUnit(term.value, s.substr(start, i - start), em, term.value);
            if (invalidUnit)
                return false;
        } else if (i < s.size() && s[i] == '%') {
            if (basis < 0)
                return false;
            ++i;
            term = {term.value * basis / 100, true};
        }
        if (!std::isfinite(term.value))
            return false;
        for (;;) {
            while (i < s.size() && isSpace(s[i]))
                ++i;
            if (i == s.size())
                return false;
            const char op = s[i++];
            if (op == '+' || op == '-') {
                const bool spaced = i < s.size() && isSpace(s[i - 2]) && isSpace(s[i]);
                if (!spaced)
                    return false;
            } else if (op != '*' && op != '/' && op != ')') {
                return false;
            }
            if (!stack[level].push(term, op))
                return false;
            if (op != ')')
                break;
            term = stack[level].sum;
            if (level == 0) {
                const bool invalidLength = i != s.size() || !term.length || std::abs(term.value) >= 2147483648.f;
                if (invalidLength)
                    return false;
                px = term.value;
                return true;
            }
            --level;
        }
    }
    return false;
}
}  // namespace

bool cssLengthPx(std::string_view text, float em, float& px) {
    text = trimmed(text);
    size_t i = 0;
    float v = 0;
    if (cssNumber(text, i, v))
        return lengthUnit(v, text.substr(i), em, px);
    return equalsNoCase(text.substr(0, 5), "calc(") && calculate(text, em, -1, px);
}

bool cssLength(std::string_view text, float em, int32_t& px) {
    float out;
    if (!cssLengthPx(text, em, out))
        return false;
    px = static_cast<int32_t>(std::lround(out));
    return true;
}

bool cssPercent(std::string_view text, float& v) {
    text = trimmed(text);
    size_t i = 0;
    return !text.empty() && text.back() == '%' && cssNumber(text, i, v) && i == text.size() - 1;
}

bool cssCoord(std::string_view text, float em, int32_t screen, int32_t& px) {
    text = trimmed(text);
    float v = 0;
    if (equalsNoCase(text.substr(0, 5), "calc(")) {
        if (!calculate(text, em, screen, v))
            return false;
        px = static_cast<int32_t>(std::lround(v));
        return true;
    }
    if (cssPercent(text, v)) {
        px = static_cast<int32_t>(std::lround(v * static_cast<float>(screen) / 100));
        return true;
    }
    return cssLength(text, em, px);
}

int cssFontSize(std::string_view text, float parentPx, float* computed) {
    text = trimmed(text);
    float v = 0;
    if (equalsNoCase(text.substr(0, 5), "calc(")) {
        if (!calculate(text, parentPx, parentPx, v))
            return 0;
    } else if (cssPercent(text, v)) {
        v = v * parentPx / 100;
    } else if (!cssLengthPx(text, parentPx, v)) {
        return 0;
    }
    if (!std::isfinite(v) || v < .5f || v > INT16_MAX)
        return 0;
    if (computed)
        *computed = v;
    return static_cast<int>(std::lround(v));
}

int cssFontWeight(std::string_view text) {
    text = trimmed(text);
    if (equalsNoCase(text, "normal") || equalsNoCase(text, "lighter")) return 400;
    if (equalsNoCase(text, "bold") || equalsNoCase(text, "bolder")) return 700;
    size_t i = 0;
    float v = 0;
    if (!cssNumber(text, i, v) || i != text.size() || v < 1 || v > 1000) return 0;
    return static_cast<int>(v);
}

// The weight in a font shorthand, before its size: font: bold 16px, font: 600 1em; 0 if none
int fontShorthandWeight(std::string_view value) {
    const P::Array<std::string_view> parts = cssParts(value);
    if (parts.size() < 2)
        return 0;  // font: 16px, or a system font name
    for (std::string_view p : parts) {
        if (const int w = cssFontWeight(p))
            return w;
        const bool startsSize = !p.empty() && (std::isdigit(static_cast<unsigned char>(p[0])) || p[0] == '.');
        if (startsSize)
            break;  // the size
    }
    return 0;
}

// The style in the font shorthand: font: italic bold 16px sans-serif; 0 for none
int fontShorthandStyle(std::string_view value) {
    const P::Array<std::string_view> parts = cssParts(value);
    if (parts.size() < 2)
        return 0;
    for (std::string_view p : parts) {
        if (equalsNoCase(p, "italic") || equalsNoCase(p, "oblique"))
            return kCssItalic;
        const bool startsSize = !p.empty() && (std::isdigit(static_cast<unsigned char>(p[0])) || p[0] == '.');
        if (startsSize)
            break;  // the size
    }
    return 0;
}

int fontShorthandSize(std::string_view value, float parentPx, float* computed) {
    const P::Array<std::string_view> parts = cssParts(value);
    if (parts.size() == 1)
        return cssFontSize(parts[0].substr(0, parts[0].find('/')), parentPx, computed);
    for (std::string_view p : parts) {
        p = p.substr(0, p.find('/'));  // 12px/1.5: the size, then the line height
        const bool numericOrEmpty = p.empty() || std::isdigit(static_cast<unsigned char>(p.back())) || p.back() == '.';
        if (numericOrEmpty)
            continue;
        if (const int px = cssFontSize(p, parentPx, computed))
            return px;
    }
    return 0;
}

TextCase cssTextCase(std::string_view value, TextCase previous) {
    if (equalsNoCase(value, "uppercase"))
        return TextCase::Upper;
    if (equalsNoCase(value, "lowercase"))
        return TextCase::Lower;
    const bool resetCase = equalsNoCase(value, "none") || equalsNoCase(value, "initial");
    if (resetCase)
        return TextCase::None;
    const bool inheritCase = equalsNoCase(value, "inherit") || equalsNoCase(value, "unset");
    if (inheritCase)
        return TextCase::Inherit;
    return previous;
}

FontFamily cssFontFamily(std::string_view value, bool* systemMetrics) {
    if (systemMetrics)
        *systemMetrics = false;
    for (auto name : cssList(value)) {
        const bool quoted = name.size() > 1 && (name.front() == '"' || name.front() == '\'') &&
                            name.front() == name.back();
        if (quoted)
            name = name.substr(1, name.size() - 2);
        if (equalsNoCase(name, "Segoe UI")) {
            if (systemMetrics)
                *systemMetrics = true;
            return FontFamily::Sans;
        }
        if (equalsNoCase(name, "Ubuntu"))
            return FontFamily::Ubuntu;
        const bool serif = equalsNoCase(name, "Times New Roman") || equalsNoCase(name, "Times") ||
                           equalsNoCase(name, "Liberation Serif") || (!quoted && equalsNoCase(name, "serif"));
        if (serif)
            return FontFamily::Serif;
        const bool wideSans = equalsNoCase(name, "Verdana") || equalsNoCase(name, "DejaVu Sans");
        if (wideSans)
            return FontFamily::DejaVu;
        const bool sans = equalsNoCase(name, "Arial") || equalsNoCase(name, "Helvetica") ||
                          equalsNoCase(name, "Liberation Sans") || (!quoted && equalsNoCase(name, "sans-serif"));
        if (sans)
            return FontFamily::Sans;
        const bool mono = equalsNoCase(name, "Courier New") || equalsNoCase(name, "Courier") ||
                          equalsNoCase(name, "Liberation Mono") || (!quoted && equalsNoCase(name, "monospace"));
        if (mono)
            return FontFamily::Mono;
        if (!quoted && equalsNoCase(name, "system-ui"))
            return FontFamily::Ubuntu;
    }
    return FontFamily::Inherit;
}

FontFamily fontShorthandFamily(std::string_view value, bool* systemMetrics) {
    if (systemMetrics)
        *systemMetrics = false;
    const auto parts = cssParts(value);
    for (size_t i = 0; i < parts.size(); ++i) {
        const auto size = parts[i].substr(0, parts[i].find('/'));
        const bool number = !size.empty() && std::isdigit(static_cast<unsigned char>(size.back()));
        if (number || !cssFontSize(size, 16))
            continue;
        auto rest = trimmed(value.substr(size.data() - value.data() + size.size()));
        if (!rest.empty() && rest.front() == '/') {
            rest = trimmed(rest.substr(1));
            const auto leading = cssParts(rest);
            if (leading.empty())
                return FontFamily::Inherit;
            rest = trimmed(rest.substr(leading.front().size()));
        }
        return cssFontFamily(rest, systemMetrics);
    }
    return FontFamily::Inherit;
}

int cssFontStyle(std::string_view text) {
    text = trimmed(text);
    if (equalsNoCase(text, "normal")) return kCssNormal;
    if (equalsNoCase(text, "italic")) return kCssItalic;
    const P::Array<std::string_view> parts = cssParts(text);  // oblique, oblique 10deg
    if (parts.empty() || parts.size() > 2 || !equalsNoCase(parts[0], "oblique")) return 0;
    if (parts.size() == 2) {
        size_t i = 0;
        float v = 0;
        if (!cssNumber(parts[1], i, v) || !equalsNoCase(parts[1].substr(i), "deg")) return 0;
    }
    return kCssItalic;
}

bool cssColor(std::string_view text, CssColor& out) {
    text = trimmed(text);
    if (text.empty()) return false;
    if (text[0] == '#') return hexColor(text.substr(1), out);
    if (equalsNoCase(text, "transparent")) {
        out = CssColor{0x000000, 0};
        return true;
    }
    const size_t open = text.find('(');
    if (open != std::string_view::npos) {
        if (open == 0 || text.back() != ')') return false;
        return functionColor(trimmed(text.substr(0, open)), text.substr(open + 1, text.size() - open - 2), out);
    }
    uint32_t rgb = 0;
    if (!cssNamedColor(text, rgb)) return false;
    out = CssColor{rgb, 255};
    return true;
}

}  // namespace UI
