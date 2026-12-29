/**
 * ui_html_flow.cpp — standard HTML elements for TelaOS (see ui_html_flow.h, docs/HTML_TAGS.md).
 *
 * Flow model:
 *   block elements  → column boxes, children stacked, gap 8 (HTML margins, simplified)
 *   inline content  → one text object per run of inline content:
 *                       plain text           → lv_label (wraps; {var} bindings stay live)
 *                       formatted text       → lv_spangroup (LV_USE_SPAN), live via updateFn
 *                       2+ links / widgets   → row-wrap of word labels (each link tappable)
 *   TelaOS tags met inside HTML content are built by parse_children() as before.
 *
 * Visual language = widget_markdown.h's colours; headings the sizes of a browser (h1 2em … h6
 * 0.67em), bold; b, strong → bold, i, em → italic, code → green. Fonts: UI::Font, twelve sizes in
 * four faces (utils/font.h).
 */
#include "lvgl.h"
#include "ui/ui_html_flow.h"
#include "ui/ui_html_objects.h"

#include "core/core.h"
#include "ui/ui_webview.h"
#include "ui/ui_svg.h"
#include "ui/css_box.h"
#include "ui/css_layout.h"
#include "ui/css_media.h"
#include "ui/css_parser.h"
#include "ui/css_text.h"
#include "ui/css_values.h"
#include "ui/dom.h"
#include "ui/ui_coords.h"
#include "ui/ui_html_internal.h"
#include "ui/ui_tag_reader.h"
#include "utils/memory_manager.h"
#include "ui/xml_utils.h"
#include "utils/font.h"
#include "utils/string_utils.h"
#include "utils/log_config.h"
#include "widgets/widget_common.h"

#include <LittleFS.h>
#include <lvgl.h>
#if LV_USE_SPAN
#include "src/widgets/span/lv_span_private.h"  // a span's text, for textContent
#endif
#if !defined(LVGL_MOCK_ENABLED)
#include "src/core/lv_obj_class_private.h"              // kHtmlBox, a class of its own
#include "src/widgets/checkbox/lv_checkbox_private.h"  // its instance, an lv_checkbox's
#endif

#include <algorithm>
#include <cmath>
#include <array>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>

using namespace UI::XmlUtils;

static const char* TAG = "html_flow";

namespace HtmlFlow {
namespace {

// ============ Visual language (palette of widget_markdown.h) ============

constexpr uint32_t kText = 0xFFFFFF;
constexpr uint32_t kH2 = 0xDDDDDD;
constexpr uint32_t kAccent = 0x4FC3F7;   // links, dt
constexpr uint32_t kDim = 0xAAAAAA;      // small, sub, sup, markers, captions
constexpr uint32_t kCode = 0x81C784;     // code, kbd, samp
constexpr uint32_t kMark = 0xFFD54F;     // mark, meter next to its optimum
constexpr uint32_t kBad = 0xE57373;      // meter far from its optimum
constexpr uint32_t kRule = 0x555555;     // hr, borders, bar track
constexpr uint32_t kPanel = 0x222222;    // dialog, placeholders
constexpr uint32_t kInherit = 0xFF000000;

constexpr int kBlockIndent = 40;  // a browser's: blockquote, figure on both sides; dd on the side lines start
constexpr int kListPad = 40;   // a list's padding on the side its lines start: a browser's 40px
constexpr int kMarkerGap = 5;  // a marker and its item: the space after "1." of a browser's marker
constexpr int kBodyPad = 8;    // HTML body margin

constexpr uint8_t kUnderline = 1;
constexpr uint8_t kStrike = 2;

// Style::weight: inherited, or the face a run asks for (font-weight 1–500, 600–1000)
constexpr uint8_t kWeightNormal = 1;
constexpr uint8_t kWeightBold = 2;

// Style::slant: inherited, or upright (font-style: normal) or italic (italic, oblique)
constexpr uint8_t kSlantNormal = 1;
constexpr uint8_t kSlantItalic = 2;

// ============ Tag table ============

enum class Kind : uint8_t { Inline, Block, Text, List, Item, Hidden, Fallback, Special };

enum Look : uint8_t {
    L_PLAIN, L_STRONG, L_EM, L_CODE, L_LINK, L_MARK, L_DIM, L_UNDER, L_STRIKE, L_QUOTE, L_BIG, L_FONT,
    L_RT, L_SKIP, L_SUB, L_SUP
};

struct TagInfo {
    const char* name;
    Kind kind;
    uint8_t look;
};

const TagInfo kTags[] = {
    // Inline text semantics (+ obsolete aliases browsers still render)
    {"a", Kind::Inline, L_LINK},        {"abbr", Kind::Inline, L_PLAIN},   {"acronym", Kind::Inline, L_PLAIN},
    {"b", Kind::Inline, L_STRONG},      {"bdi", Kind::Inline, L_PLAIN},    {"bdo", Kind::Inline, L_PLAIN},
    {"big", Kind::Inline, L_BIG},       {"cite", Kind::Inline, L_EM},      {"code", Kind::Inline, L_CODE},
    {"data", Kind::Inline, L_PLAIN},    {"del", Kind::Inline, L_STRIKE},   {"dfn", Kind::Inline, L_EM},
    {"em", Kind::Inline, L_EM},         {"font", Kind::Inline, L_FONT},    {"i", Kind::Inline, L_EM},
    {"ins", Kind::Inline, L_UNDER},     {"kbd", Kind::Inline, L_CODE},     {"mark", Kind::Inline, L_MARK},
    {"nobr", Kind::Inline, L_PLAIN},    {"output", Kind::Inline, L_PLAIN}, {"q", Kind::Inline, L_QUOTE},
    {"rb", Kind::Inline, L_PLAIN},      {"rp", Kind::Inline, L_SKIP},      {"rt", Kind::Inline, L_RT},
    {"rtc", Kind::Inline, L_RT},        {"ruby", Kind::Inline, L_PLAIN},   {"s", Kind::Inline, L_STRIKE},
    {"samp", Kind::Inline, L_CODE},     {"small", Kind::Inline, L_DIM},    {"span", Kind::Inline, L_PLAIN},
    {"strike", Kind::Inline, L_STRIKE}, {"strong", Kind::Inline, L_STRONG}, {"sub", Kind::Inline, L_SUB},
    {"sup", Kind::Inline, L_SUP},       {"time", Kind::Inline, L_PLAIN},   {"tt", Kind::Inline, L_CODE},
    {"u", Kind::Inline, L_UNDER},       {"var", Kind::Inline, L_EM},
    // Shadow DOM placeholders and dropped elements: in a page, browsers just show their content
    {"content", Kind::Inline, L_PLAIN}, {"menuitem", Kind::Inline, L_PLAIN}, {"shadow", Kind::Inline, L_PLAIN},
    {"slot", Kind::Inline, L_PLAIN},
    // Blocks
    {"address", Kind::Block, 0},   {"article", Kind::Block, 0}, {"aside", Kind::Block, 0},
    {"blockquote", Kind::Block, 0}, {"body", Kind::Block, 0},   {"center", Kind::Block, 0},
    {"dd", Kind::Block, 0},        {"dl", Kind::Block, 0},      {"fieldset", Kind::Block, 0},
    {"figure", Kind::Block, 0},    {"footer", Kind::Block, 0},  {"form", Kind::Block, 0},
    {"header", Kind::Block, 0},    {"hgroup", Kind::Block, 0},  {"main", Kind::Block, 0},
    {"nav", Kind::Block, 0},       {"search", Kind::Block, 0},  {"section", Kind::Block, 0},
    // Text blocks
    {"caption", Kind::Text, 0}, {"dt", Kind::Text, 0}, {"figcaption", Kind::Text, 0}, {"h1", Kind::Text, 0},
    {"h2", Kind::Text, 0},      {"h3", Kind::Text, 0}, {"h4", Kind::Text, 0},         {"h5", Kind::Text, 0},
    {"h6", Kind::Text, 0},      {"legend", Kind::Text, 0}, {"p", Kind::Text, 0},      {"summary", Kind::Text, 0},
    // Lists
    {"dir", Kind::List, 0}, {"menu", Kind::List, 0}, {"ol", Kind::List, 0}, {"ul", Kind::List, 0},
    {"li", Kind::Item, 0},
    // Special handling
    {"br", Kind::Special, 0},        {"details", Kind::Special, 0}, {"dialog", Kind::Special, 0},
    {"hr", Kind::Special, 0},        {"html", Kind::Special, 0},    {"img", Kind::Special, 0},
    {"input", Kind::Special, 0},     {"listing", Kind::Special, 0}, {"marquee", Kind::Special, 0},
    {"meter", Kind::Special, 0},     {"picture", Kind::Special, 0}, {"plaintext", Kind::Special, 0},
    {"pre", Kind::Special, 0},       {"progress", Kind::Special, 0}, {"style", Kind::Special, 0},
    {"tbody", Kind::Special, 0},     {"textarea", Kind::Special, 0}, {"tfoot", Kind::Special, 0},
    {"th", Kind::Special, 0},        {"thead", Kind::Special, 0},   {"wbr", Kind::Special, 0},
    {"xmp", Kind::Special, 0},
    // Not rendered, as in a browser
    {"area", Kind::Hidden, 0},     {"base", Kind::Hidden, 0},     {"col", Kind::Hidden, 0},
    {"colgroup", Kind::Hidden, 0}, {"datalist", Kind::Hidden, 0}, {"frame", Kind::Hidden, 0},
    {"frameset", Kind::Hidden, 0}, {"head", Kind::Hidden, 0},     {"link", Kind::Hidden, 0},
    {"map", Kind::Hidden, 0},      {"meta", Kind::Hidden, 0},     {"noembed", Kind::Hidden, 0},
    {"noframes", Kind::Hidden, 0}, {"noscript", Kind::Hidden, 0}, {"optgroup", Kind::Hidden, 0},
    {"option", Kind::Hidden, 0},   {"param", Kind::Hidden, 0},    {"script", Kind::Hidden, 0},
    {"source", Kind::Hidden, 0},   {"template", Kind::Hidden, 0}, {"title", Kind::Hidden, 0},
    {"track", Kind::Hidden, 0},
    // Embedded content the watch cannot play: fallback content, else a placeholder box
    {"applet", Kind::Fallback, 0}, {"audio", Kind::Fallback, 0},  {"embed", Kind::Fallback, 0},
    {"fencedframe", Kind::Fallback, 0}, {"iframe", Kind::Fallback, 0}, {"math", Kind::Fallback, 0},
    {"object", Kind::Fallback, 0}, {"portal", Kind::Fallback, 0}, {"svg", Kind::Fallback, 0},
    {"video", Kind::Fallback, 0},
};

const TagInfo* info(std::string_view name) {
    for (const auto& t : kTags) {
        if (name == t.name) return &t;
    }
    return nullptr;
}

// Whether a tag name is b. Out of line, as the strcmp it replaces: a few hundred places ask, and
// the flash of the watch is short.
[[gnu::noinline]] bool is(std::string_view a, std::string_view b) { return a == b; }
[[gnu::noinline]] bool is(const char* a, const char* b) { return std::string_view(a) == std::string_view(b); }

// Whether n is one of names
[[gnu::noinline]] bool oneOf(std::string_view n, const char* const* names, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (n == names[i]) return true;
    }
    return false;
}
template <size_t N>
bool oneOf(std::string_view n, const char* const (&names)[N]) {
    return oneOf(n, names, N);
}

// ASCII letters in any case are the same: tag and attribute names
[[gnu::noinline]] bool sameNoCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (tolower(static_cast<unsigned char>(a[i])) != tolower(static_cast<unsigned char>(b[i]))) return false;
    }
    return true;
}

bool isTelaTag(std::string_view n) {
    static constexpr const char* kTela[] = {"label", "button", "switch", "slider", "input", "canvas",
                                                 "image", "markdown", "webview", "qr", "tabs", "tab", "select", "list",
                                                 "item", "div", "table", "tr", "td", "page", "group"};
    return oneOf(n, kTela);
}

bool isVoidName(std::string_view n) {
    static constexpr const char* kVoid[] = {"area", "base", "br", "col", "embed", "hr", "img", "input",
                                                 "link", "meta", "param", "source", "track", "wbr", "frame"};
    return oneOf(n, kVoid);
}

// Inline-level replaced elements and form controls: sit inside a line of text
bool isAtomName(std::string_view n) {
    static constexpr const char* kAtom[] = {"img", "picture", "input", "button", "select", "textarea", "label",
                                                 "progress", "meter", "image", "switch", "slider", "canvas"};
    return oneOf(n, kAtom);
}

// ============ Attributes ============

bool hasAttr(const char* s, const char* e, std::string_view name) {
    return UI::Attrs(std::string_view(s, static_cast<size_t>(e - s))).has(name);
}

double attrNum(const char* s, const char* e, const char* name, double def) {
    P::String v = getAttr(s, e, name);
    if (v.empty()) return def;
    char* end = nullptr;
    const double d = strtod(v.c_str(), &end);
    return end == v.c_str() ? def : d;
}

P::String lower(const P::String& s) {
    P::String r = s;
    for (auto& c : r) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return r;
}

// ============ Element reference ============

// A tag name, lower-case, as the walkers read it from the page: at most 23 characters, a longer one
// is cut there. Compares and passes as a string_view.
class TagName {
public:
    TagName() = default;
    explicit TagName(std::string_view s)
        : len_(static_cast<uint8_t>(std::min(s.size(), kMax))) {
        std::copy_n(s.data(), len_, chars_.begin());
    }
    TagName(const char* s) {  // NOLINT(google-explicit-constructor)
        while (len_ < kMax && s[len_]) {
            chars_[len_] = s[len_];
            ++len_;
        }
    }

    // c at the end; false if the name is full
    bool push(char c) {
        if (len_ >= kMax) return false;
        chars_[len_++] = c;
        chars_[len_] = '\0';
        return true;
    }
    bool empty() const { return len_ == 0; }
    char operator[](size_t i) const { return i <= len_ ? chars_[i] : '\0'; }
    const char* c_str() const { return chars_.data(); }
    operator std::string_view() const { return {chars_.data(), len_}; }  // NOLINT(google-explicit-constructor)

private:
    static constexpr size_t kMax = 23;
    std::array<char, kMax + 1> chars_{};
    uint8_t len_ = 0;
};

// Whether a tag name is b: two pointers, as the strcmp it replaces
[[gnu::noinline]] bool is(const TagName& a, const char* b) { return std::string_view(a) == std::string_view(b); }

struct TagRef {
    TagName name;
    const char* src = nullptr;     // '<' (null when called from parse_children)
    const char* astart = nullptr;  // attributes
    const char* aend = nullptr;    // at '>'
    const char* cstart = nullptr;  // content
    const char* cend = nullptr;
    const char* next = nullptr;    // after the element
};

// The page walker and the HTML flow layer share a single token boundary.
bool openToken(const char* p, const char* end, TagName& name, Markup& token) {
    if (end - p < 2 || *p != '<')
        return false;
    if (!isalpha(static_cast<unsigned char>(p[1])))
        return false;
    size_t pos = 0;
    token = nextMarkup({p, static_cast<size_t>(end - p)}, pos);
    if (token.kind != Markup::Open)
        return false;
    name = TagName();
    for (char c : token.name) {
        const auto lower = c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
        if (!name.push(lower))
            break;
    }
    return true;
}

bool commentAt(const char* p, const char* end) { return end - p >= 4 && std::string_view(p, 4) == "<!--"; }

// Keep token temporaries off each recursive walk frame (see sim_stack.h).
[[gnu::noinline]] const char* skipMarkup(const char* p, const char* end) {
    size_t pos = 0;
    nextMarkup({p, static_cast<size_t>(end - p)}, pos);
    return p + pos;
}

// ---- Omitted end tags: <li>one<li>two, <p>one<p>two, <dt>term<dd>definition ----

bool closesP(std::string_view n) {  // a start tag that ends an open <p>
    static constexpr const char* kClose[] = {
        "address", "article", "aside", "blockquote", "details", "dialog", "div", "dl", "fieldset", "figcaption",
        "figure", "footer", "form", "h1", "h2", "h3", "h4", "h5", "h6", "header", "hgroup", "hr", "main", "menu",
        "nav", "ol", "p", "pre", "search", "section", "table", "td", "th", "tr", "ul"};
    return oneOf(n, kClose);
}

bool optionalEnd(std::string_view n) {
    static constexpr const char* kOpt[] = {"li", "dt", "dd", "p", "rt", "rp", "option", "optgroup",
                                                "thead", "tbody", "tfoot", "tr", "td", "th"};
    return oneOf(n, kOpt);
}

// Does start tag `next` end the open element `open` (same level)?
bool impliedEnd(const char* open, const char* next) {
    auto any = [next](std::initializer_list<const char*> names) {
        for (const char* n : names) {
            if (is(n, next)) return true;
        }
        return false;
    };
    if (is(open, "li")) return any({"li"});
    if (is(open, "dt") || is(open, "dd")) return any({"dt", "dd"});
    if (is(open, "rt") || is(open, "rp")) return any({"rt", "rp"});
    if (is(open, "option")) return any({"option", "optgroup"});
    if (is(open, "optgroup")) return any({"optgroup"});
    if (is(open, "thead") || is(open, "tbody")) return any({"tbody", "tfoot"});
    if (is(open, "tr")) return any({"tr", "thead", "tbody", "tfoot"});
    if (is(open, "td") || is(open, "th")) return any({"td", "th", "tr", "thead", "tbody", "tfoot"});
    if (is(open, "p")) return closesP(next);
    return false;
}

bool readStart(const char* p, const char* end, TagRef& t);
void finishTag(const char* end, TagRef& t, LessThan mode = LessThan::Source);

// Where an element without its end tag ends: at a sibling that implies it, or at the parent's end
const char* impliedClose(const char* p, const char* end, const char* name) {
    while (p < end) {
        p = static_cast<const char*>(memchr(p, '<', end - p));
        if (!p) return end;
        if (commentAt(p, end)) {
            p = skipMarkup(p, end);
            continue;
        }
        if (p + 1 < end && p[1] == '/') return p;  // the parent's end tag
        TagRef c;
        if (!readStart(p, end, c)) {
            ++p;
            continue;
        }
        if (impliedEnd(name, c.name.c_str()))
            return p;
        p = c.next;
        if (isVoidName(c.name) || c.aend[-1] == '/')
            continue;
        // Skip a complete child without recursively resolving its optional
        // end. If omitted, the next token may itself imply our end.
        const std::string_view tail(p, static_cast<size_t>(end - p));
        size_t after;
        const auto close = closingTag(tail, 0, c.name.c_str(), true, &after);
        if (close != tail.npos)
            p += after;
    }
    return end;
}

bool readStart(const char* p, const char* end, TagRef& t) {
    t = TagRef{};
    Markup token;
    if (!openToken(p, end, t.name, token))
        return false;
    t.src = p;
    t.astart = token.attrs.data();
    t.aend = t.astart + token.attrs.size();
    t.cstart = t.cend = t.next = t.aend + 1;
    return true;
}

[[gnu::noinline]] bool readTag(const char* p, const char* end, TagRef& t, LessThan mode = LessThan::Source) {
    if (!readStart(p, end, t))
        return false;
    finishTag(end, t, mode);
    return true;
}

void finishTag(const char* end, TagRef& t, LessThan mode) {
    const char* q = t.aend;
    const bool selfClose = q > t.astart && *(q - 1) == '/';
    if (selfClose || isVoidName(t.name))
        return;
    const std::string_view tail(q + 1, static_cast<size_t>(end - (q + 1)));
    size_t after;
    const auto pos = closingTag(tail, 0, t.name.c_str(), true, &after, mode);
    const char* close = pos == std::string_view::npos ? nullptr : tail.data() + pos;
    const bool impliedPossible = optionalEnd(t.name) && (!close || memchr(tail.data(), '<', pos));
    if (impliedPossible) {
        // <li>, <p>, <dd> may omit the end tag: then the next sibling that implies it ends them
        // (<li>a<li>b, <p>a<div>), not a later </li> of another list
        const char* implied = impliedClose(q + 1, end, t.name.c_str());
        if (!close || close > end || implied < close) {
            t.cend = t.next = implied;
            return;
        }
    } else if (!close || close > end) {
        // The enclosing block bounds the input. Reading an unterminated
        // list as empty would leave every item outside its list.
        const bool list = is(t.name, "ul") || is(t.name, "ol") || is(t.name, "dl");
        if (list && g_core.app().isHtmlDocument())
            t.cend = t.next = end;
        return;
    }
    t.cend = close;
    t.next = tail.data() + after;
}

TagRef refFrom(const char* tag, const char* astart, const char* aend, const char* content) {
    TagRef t;
    t.name = tag;
    t.astart = astart;
    t.aend = aend;
    t.cstart = content ? content : "";
    t.cend = t.cstart + strlen(t.cstart);
    t.next = t.cend;
    return t;
}

P::String attr(const TagRef& t, const char* name) { return getAttr(t.astart, t.aend, name); }
bool has(const TagRef& t, const char* name) { return hasAttr(t.astart, t.aend, name); }

// Raw attribute text of a start tag, for CSS. It points into the page even when empty: the
// place tells one element from another (UI::CssScope)
std::string_view rawAttrs(const TagRef& t) {
    if (!t.astart) return {};
    return std::string_view(t.astart, t.aend > t.astart ? static_cast<size_t>(t.aend - t.astart) : 0);
}

// While its content is built, t is an ancestor for CSS selectors (nav a, ul > li)
struct Inside : UI::CssScope {
    explicit Inside(const TagRef& t)
        : UI::CssScope(t.name, rawAttrs(t),
                       t.cstart ? std::string_view(t.cstart, t.cend > t.cstart ? static_cast<size_t>(t.cend - t.cstart) : 0)
                                : std::string_view()) {}
};

// ============ Entities, whitespace ============

using UI::StringUtils::appendUtf8;
using UI::StringUtils::decodeEntity;

// ============ Look and styles ============

constexpr int32_t kInheritLineHeight = INT32_MIN;
// Superscripts move by thirds of an em, subscripts by fifths. Keep both
// exact until we know the baselines and bottoms of the paragraph's lines.
constexpr int32_t kUnits = 15;

int32_t roundedOffset(int32_t value) {
    return (value + (value < 0 ? -kUnits / 2 : kUnits / 2)) / kUnits;
}

struct Style {  // inline run style
    uint32_t color = kInherit;
    int font = 0;
    int32_t lineHeight = kInheritLineHeight;
    uint8_t opa = LV_OPA_COVER;  // the color's alpha: rgba(), #RRGGBBAA
    uint8_t weight = 0;  // 0: as the text around, kWeightNormal, kWeightBold
    uint8_t slant = 0;   // 0: as the text around, kSlantNormal, kSlantItalic
    UI::FontFamily family = UI::FontFamily::Inherit;
    bool middle = false;
    int8_t glyphFallback = -1;
    UI::TextCase textCase = UI::TextCase::Inherit;
    uint8_t decor = 0;
    int16_t shift = 0;  // cumulative offset in fifteenths of a pixel, positive down
    P::String href;
    P::String onclick;
    bool same(const Style& o) const {
        return color == o.color && opa == o.opa && font == o.font && weight == o.weight && slant == o.slant &&
               family == o.family && decor == o.decor && shift == o.shift && lineHeight == o.lineHeight &&
               middle == o.middle && textCase == o.textCase &&
               glyphFallback == o.glyphFallback && href == o.href && onclick == o.onclick;
    }
    bool plain() const {
        return color == kInherit && opa == LV_OPA_COVER && !font && !weight && !slant && !decor && !shift &&
               !middle && textCase == UI::TextCase::Inherit &&
               glyphFallback < 0 && family == UI::FontFamily::Inherit && lineHeight == kInheritLineHeight &&
               href.empty() && onclick.empty();
    }
    bool link() const { return !href.empty() || !onclick.empty(); }
};

// The style of a run that starts plain: one for every walk that starts so, not a temporary in the
// frame of each function a page goes down through
const Style& plainStyle() {
    static const Style plain;
    return plain;
}

struct TextLook {  // block text look
    int font = 0;
    bool bold = false;
    uint32_t color = kInherit;
    int align = -1;
    bool mono = false;
};

// h1 … h6 of a browser's style sheet: their font-size in em of the text around them
constexpr float kHeadingEm[] = {2.0f, 1.5f, 1.17f, 1.0f, 0.83f, 0.67f};

// around: the size of the text the element is in, px
TextLook lookFor(std::string_view n, int around) {
    TextLook l;
    // Headings are bold and as large as in a browser. Down to a whole pixel first: h3 is 18.72px,
    // drawn at 18; h5, 13.28, at 14; h6, 10.72, at 12, the smallest there is
    if (n.size() == 2 && n[0] == 'h' && n[1] >= '1' && n[1] <= '6') {
        l.font = static_cast<int>(static_cast<float>(around) * kHeadingEm[n[1] - '1']);
        if (!g_core.app().isHtmlDocument())
            l.color = n[1] == '1' ? kText : kH2;
        l.bold = true;
    } else if (is(n, "dt")) l.color = kAccent;
    else if (is(n, "caption")) l.color = kDim, l.align = LV_TEXT_ALIGN_CENTER;
    else if (is(n, "figcaption") || is(n, "legend")) l.color = kDim;
    return l;
}

void setFace(lv_obj_t* o, const lv_font_t* font) {
    const auto* previous = lv_obj_get_style_text_font(o, LV_PART_MAIN);
    lv_obj_set_style_text_font(o, UI::Font::styled(font, previous), LV_PART_MAIN);
}

void applyLook(lv_obj_t* o, const TextLook& l) {
    if (l.mono) {
        const auto* around = lv_obj_get_style_text_font(o, LV_PART_MAIN);
        const auto* mono = UI::Font::get(UI::Font::sizeOf(around), UI::Font::isBold(around),
                                         UI::Font::isItalic(around), UI::FontFamily::Mono);
        setFace(o, mono);
    } else if (l.font) {
        const auto family = UI::Font::familyOf(lv_obj_get_style_text_font(o, LV_PART_MAIN));
        setFace(o, UI::Font::get(l.font, l.bold, false, family));
    }
    if (l.color != kInherit) lv_obj_set_style_text_color(o, lv_color_hex(l.color), LV_PART_MAIN);
    if (l.align >= 0) lv_obj_set_style_text_align(o, static_cast<lv_text_align_t>(l.align), LV_PART_MAIN);
}

// The font of a run: its own size, weight and slant, or those of the text around it (around: the
// font its object inherits); nullptr when it has none and simply takes that font
const lv_font_t* runFont(const Style& st, const lv_font_t* around) {
    const bool inherited = st.family == UI::FontFamily::Inherit;
    if (!st.font && !st.weight && !st.slant && inherited) {
        if (st.glyphFallback < 0 && st.textCase == UI::TextCase::Inherit)
            return nullptr;
        return UI::Font::styled(around, around, st.textCase, st.glyphFallback);
    }
    const int size = st.font ? st.font : UI::Font::sizeOf(around);
    const bool bold = st.weight ? st.weight == kWeightBold : UI::Font::isBold(around);
    const bool italic = st.slant ? st.slant == kSlantItalic : UI::Font::isItalic(around);
    const auto family = inherited ? UI::Font::familyOf(around) : st.family;
    return UI::Font::styled(UI::Font::get(size, bold, italic, family), around, st.textCase, st.glyphFallback);
}

// <font size="1..7">, "+1", "-1" (of 3): the sizes a browser gives them, x-small to xxx-large
int fontForHtmlSize(const P::String& size) {
    if (size.empty()) return 0;
    static constexpr int kPx[] = {10, 13, 16, 18, 24, 32, 48};
    int v = atoi(size.c_str());
    if (size[0] == '+' || size[0] == '-') v = 3 + v;  // atoi keeps the sign
    return kPx[std::min(std::max(v, 1), 7) - 1];
}

P::Array<UI::CssDecl> textDecls(const TagRef& t) {
    UI::CssElement el;
    el.tag = t.name;
    el.attrs = rawAttrs(t);
    UI::Css::findAttr(el.attrs, "id", el.id);
    UI::Css::findAttr(el.attrs, "class", el.classes);
    return UI::Css::instance().cascade(el, attr(t, "style"));
}

struct InlineLayout {
    bool block = false;
    bool positioned = false;
    bool floated = false;
    bool decorated = false;
    bool spaced = false;
    bool inlineBox = false;
    bool hidden = false;
};

// blockFont: the font size of the text the run is in (h1: 48), 0 for the default.
// uaFont: the size the element has when no rule of the page sizes it (an icon: 24), 0 for none.
[[gnu::noinline]] Style derive(const Style& base, const TagRef& t, uint8_t look, int blockFont,
                               int uaFont, InlineLayout& layout) {
    Style s = base;
    // em and % in font-size, and <big>: of the font the run is in
    const float parentPx = static_cast<float>(base.font > 0 ? base.font : blockFont > 0 ? blockFont : UI::Font::SMALL);
    switch (look) {
        case L_STRONG: s.weight = kWeightBold; break;  // b, strong: the bold face, as in a browser
        case L_EM: s.slant = kSlantItalic; break;  // i, em, cite, var, dfn: the italic face, as in a browser
        case L_DIM: case L_RT: s.color = kDim; break;
        case L_SUB:  // font-size: smaller, the baseline down a fifth of the text around and 1px, as Chromium
        case L_SUP: {  // ... up a third and 1px
            s.color = kDim;
            s.font = static_cast<int>(parentPx / 1.2f + 0.5f);
            break;
        }
        case L_CODE:
            s.color = kCode;
            s.family = UI::FontFamily::Mono;
            break;
        case L_MARK: s.color = kMark; break;
        case L_UNDER: s.decor |= kUnderline; break;
        case L_STRIKE: s.decor |= kStrike; break;
        case L_BIG: s.font = static_cast<int>(parentPx * 1.2f + 0.5f); break;  // font-size: larger, as Chromium
        case L_LINK: {
            s.href = UI::StringUtils::decodeEntities(attr(t, "href"), UI::StringUtils::EntityContext::Attribute);
            s.onclick = attr(t, "onclick");
            if (s.link()) {
                s.color = g_core.app().isHtmlDocument() ? UI::Css::instance().documentLink() : kAccent;
                s.decor |= kUnderline;
            }
            break;
        }
        case L_FONT: {
            const auto family = UI::cssFontFamily(attr(t, "face"));
            if (family != UI::FontFamily::Inherit)
                s.family = family;
            P::String c = attr(t, "color");
            if (is_color(c.c_str())) s.color = parse_color(c.c_str());  // an invalid color is ignored
            if (int f = fontForHtmlSize(attr(t, "size"))) s.font = f;
            break;
        }
        default: break;
    }
    // Style sheet rules for this element (nav a, .menu a, a.btn) and its style="". A run of text has
    // no object of its own, so it takes what a run can show: color, font size and weight, decoration.
    bool sized = false;
    bool imageText = false;
    const auto decls = textDecls(t);
    std::string_view height;
    const auto isInlineSpacing = [](std::string_view property) {
        return property == "margin" || property == "margin-left" || property == "margin-right" ||
               property == "padding" || property == "padding-left" || property == "padding-right";
    };
    for (const UI::CssDecl& d : decls) {
        if (d.name == "color") {
            UI::CssColor c;
            if (sameNoCase(d.value, "inherit")) {
                s.color = base.color;
                s.opa = base.opa;
            } else if (UI::cssColor(d.value, c)) {  // an invalid color is ignored
                s.color = c.rgb;
                s.opa = c.alpha;
            }
        } else if (d.name == "font-size") {
            if (const int px = UI::cssFontSize(d.value, parentPx); px > 0) s.font = px, sized = true;
        } else if (d.name == "line-height") {
            height = d.value;
        } else if (d.name == "text-indent") {
            int32_t indent = 0;
            imageText = UI::cssLength(d.value, parentPx, indent) && indent < -UI::WebView::width();
        } else if (d.name == "clip-path" && sameNoCase(d.value, "inset(50%)")) {
            // An empty clip on inline helper text must not leak into its link.
            layout.hidden = true;
            return s;
        } else if (d.name == "display") {
            layout.hidden = sameNoCase(d.value, "none");
            layout.block = sameNoCase(d.value, "block") || sameNoCase(d.value, "flex");
            layout.inlineBox = sameNoCase(d.value, "inline-block") || sameNoCase(d.value, "inline-flex");
        } else if (d.name == "background" || d.name == "background-color") {
            layout.decorated = true;
        } else if (isInlineSpacing(d.name)) {
            if (d.value != "0" && d.value != "0px" && d.value != "auto")
                layout.spaced = true;
        } else if (d.name == "border") {
            layout.decorated = layout.decorated || d.value != "none";
        } else if (d.name == "position") {
            layout.positioned = sameNoCase(d.value, "absolute") || sameNoCase(d.value, "fixed");
        } else if (d.name == "float") {
            layout.floated = sameNoCase(d.value, "right");
        } else if (d.name == "vertical-align") {
            s.middle = sameNoCase(d.value, "middle");
        } else if (d.name == "text-transform") {
            s.textCase = UI::cssTextCase(d.value, s.textCase);
            if (s.textCase == UI::TextCase::Inherit)
                s.textCase = base.textCase;
        } else if (d.name == "-tela-glyph-fallback") {
            if (sameNoCase(d.value, "auto"))
                s.glyphFallback = 1;
            if (sameNoCase(d.value, "none"))
                s.glyphFallback = 0;
        } else if (d.name == "font-family" || d.name == "font") {
            const bool shorthand = d.name == "font";
            const auto family = shorthand ? UI::fontShorthandFamily(d.value) : UI::cssFontFamily(d.value);
            s.family = family == UI::FontFamily::Inherit ? base.family : family;
            if (shorthand) {
                const int px = UI::fontShorthandSize(d.value, parentPx);
                if (px > 0) {
                    s.font = px;
                    sized = true;
                    s.weight = UI::fontShorthandWeight(d.value) >= 600 ? kWeightBold : kWeightNormal;
                    s.slant = UI::fontShorthandStyle(d.value) == UI::kCssItalic ? kSlantItalic : kSlantNormal;
                }
            }
        } else if (d.name == "font-weight") {
            if (const int w = UI::cssFontWeight(d.value)) s.weight = w >= 600 ? kWeightBold : kWeightNormal;
        } else if (d.name == "font-style") {
            if (const int f = UI::cssFontStyle(d.value)) s.slant = f == UI::kCssItalic ? kSlantItalic : kSlantNormal;
        } else if (d.name == "text-decoration" || d.name == "text-decoration-line") {
            const P::String v = lower(d.value);
            if (v.find("none") != P::String::npos) s.decor = 0;
            if (v.find("underline") != P::String::npos) s.decor |= kUnderline;
            if (v.find("line-through") != P::String::npos) s.decor |= kStrike;
        }
    }
    if (uaFont && !sized) s.font = uaFont;
    if (look == L_SUB || look == L_SUP) {
        // Derive "smaller" and its shift from the same em. When CSS supplies
        // its own size the baseline is relative to the rendered parent face.
        const int parent = std::min<int>(static_cast<int>(parentPx), INT16_MAX);
        const int px = sized ? UI::Font::nearest(parent) : parent;
        int delta = look == L_SUB ? px * (kUnits / 5) + kUnits : -px * (kUnits / 3) - kUnits;
        // Snap a substituted face before positioning its descendants.
        if (s.font != UI::Font::nearest(s.font))
            delta = roundedOffset(delta) * kUnits;
        s.shift = static_cast<int16_t>(std::clamp<int>(base.shift + delta, INT16_MIN, INT16_MAX));
    }
    int32_t rule = 0;
    // CSS sprite backgrounds are not painted here. Keep their alternative
    // text readable even if the sheet hides it under the intended sprite.
    if (imageText && layout.inlineBox && s.opa == LV_OPA_TRANSP) {
        const bool sprite = std::any_of(decls.begin(), decls.end(), [](const auto& d) {
            return d.name == "background-image" && d.value.find("url(") != P::String::npos;
        });
        if (sprite) {
            s.color = base.color;
            s.opa = base.opa;
        }
    }
    const float em = s.font ? s.font : parentPx;
    if (!height.empty() && UI::cssLineHeight(height, em, rule))
        s.lineHeight = rule;
    return s;
}

// ============ Icons ============

// The classes of Google's icon markup. Rounded and Sharp are drawn as Outlined, the one set the
// watch has (data/system/fonts/, scripts/make_fonts.py)
bool isIconClass(std::string_view classes) {
    static constexpr std::string_view kIconClasses[] = {
        "material-symbols-outlined", "material-symbols-rounded", "material-symbols-sharp",
        "material-icons", "material-icons-outlined", "material-icons-round", "material-icons-sharp"};
    constexpr std::string_view kSpace = " \t\r\n\f";
    for (size_t i = classes.find_first_not_of(kSpace); i != std::string_view::npos;
         i = classes.find_first_not_of(kSpace, i)) {
        const std::string_view c = classes.substr(i, classes.find_first_of(kSpace, i) - i);
        if (std::find(std::begin(kIconClasses), std::end(kIconClasses), c) != std::end(kIconClasses)) return true;
        i += c.size();
    }
    return false;
}

constexpr int kIconPx = 24;  // Google's style sheet sizes the icon classes so

// ============ Registry: containers built by this layer ============
//
// LV_EVENT_DELETE can run after static destructors at simulator shutdown (#67).
FlowLayout& boxes = *P::create<FlowLayout>().release();
FormControls& forms = *P::create<FormControls>().release();
// The decimal digits of n: "42", "-7" (std::to_string: the firmware has it already)
P::String decimal(int n) { return std::to_string(n).c_str(); }

// An id for an element the page gave none: _html_0, _html_1…
P::String autoId() {
    static int next = 0;  // unique across all live documents
    return "_html_" + decimal(next++);
}

void onFlowLayout(lv_event_t* e);

// ============ Margins: a browser's, collapsing ============
//
// A block has the margins a browser gives it above and below (its style sheet: <p> 1em, <h2>
// 0.83em of its own font…), or those of the page's CSS. Between two blocks there is the larger of
// the two: margins collapse. The first child's margin above comes out of its parent and joins the
// parent's when nothing (a padding, a border) is between them, the last child's below too; the
// body's 8px joins its first and last child's. LVGL's flex adds margins up: the margins written
// into the objects are the used ones, so that the sums are the collapsed margins. They are worked
// out again each time flex lays a box out: a child shown, hidden, added or gone changes them.

enum Side { kAbove = 0, kBelow = 1 };
constexpr lv_style_prop_t kMarginProp[] = {LV_STYLE_MARGIN_TOP, LV_STYLE_MARGIN_BOTTOM};

// While the flow builds a control in its lines: browserSized()
class BrowserSized {
public:
    BrowserSized() { ++depth; }
    ~BrowserSized() { --depth; }
    BrowserSized(const BrowserSized&) = delete;
    BrowserSized& operator=(const BrowserSized&) = delete;
    static bool active() { return depth > 0; }

private:
    inline static int depth = 0;
};

// CSS: the largest of the positive margins plus the most negative of the negative ones
int collapsed(int a, int b) { return std::max({a, b, 0}) + std::min({a, b, 0}); }


lv_obj_t* plainObj(lv_obj_t* parent) {
    lv_obj_t* o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

// A flow box: its children one under another, nothing between them but their margins
[[gnu::noinline]] lv_obj_t* newBox(lv_obj_t* parent) {
    lv_obj_t* b = plainObj(parent);
    lv_obj_set_width(b, lv_pct(100));
    lv_obj_set_height(b, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    UI::letOverflow(b);  // what sticks out of an HTML block shows, as in a browser; overflow: hidden clips
    boxes.track(b, onFlowLayout);
    return b;
}

// HTML content makes a content-sized TelaOS div a block: full width, like <div> in a browser
// (a 100%-wide child of a content-sized parent would have nothing to measure against)
void fillWidth(lv_obj_t* o) {
#if !defined(LVGL_MOCK_ENABLED)
    if (lv_obj_get_style_width(o, LV_PART_MAIN) == LV_SIZE_CONTENT) lv_obj_set_width(o, lv_pct(100));
#else
    (void)o;
#endif
}

// Text defaults for a TelaOS container that now holds HTML text (keeps its own CSS)
void textDefaults(lv_obj_t* o) {
#if !defined(LVGL_MOCK_ENABLED)
    lv_style_value_t v;
    if (lv_obj_get_local_style_prop(o, LV_STYLE_TEXT_FONT, &v, LV_PART_MAIN) != LV_STYLE_RES_FOUND)
        setFace(o, UI::Font::defaultFont());
    if (lv_obj_get_local_style_prop(o, LV_STYLE_TEXT_COLOR, &v, LV_PART_MAIN) != LV_STYLE_RES_FOUND)
        lv_obj_set_style_text_color(o, lv_color_hex(kText), LV_PART_MAIN);
#else
    lv_obj_set_style_text_font(o, Font::get(UI::Font::SMALL), LV_PART_MAIN);
#endif
}

// The root box of host's HTML is a body, with the body's 8px margin: host is a page, a tab, or a
// TelaOS container standing on its own (placed by TelaOS). A container in the flow of a page is a
// browser's <div>: the body is around it already, it has no margin of its own
bool hostsBody(lv_obj_t* host) {
    lv_obj_t* const around = host ? lv_obj_get_parent(host) : nullptr;
    return !(around && boxes.contains(around));
}

// HTML placed straight into a page or TelaOS container goes into its one implicit root box,
// which also takes the container's TelaOS widgets that have no x/y/align (see parse_children)
lv_obj_t* flowParent(lv_obj_t* parent) {
    if (boxes.contains(parent))
        return parent;
    if (auto* root = boxes.rootOf(parent))
        return root;
    fillWidth(parent);
    lv_obj_t* root = newBox(parent);
    lv_obj_set_style_pad_all(root, hostsBody(parent) ? kBodyPad : 0, LV_PART_MAIN);
    setFace(root, UI::Font::defaultFont());
    lv_obj_set_style_text_color(root, lv_color_hex(kText), LV_PART_MAIN);
    boxes.setRoot(parent, root);
    // a long document scrolls, like a page in a browser
    lv_obj_add_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(parent, LV_DIR_VER);
    return root;
}

// Nearest ancestor that is not a flow box: page or TelaOS container (for dialogs)
lv_obj_t* hostOf(lv_obj_t* box) {
    lv_obj_t* o = box;
    while (o && boxes.contains(o)) o = lv_obj_get_parent(o);
    return o ? o : box;
}

// ============ Clicks: links, onclick ============

struct Action {
    P::String href;
    P::String onclick;
};

void onActionClick(lv_event_t* e) {
    UI::WebView::Scope scope(e);
    auto* a = static_cast<Action*>(lv_event_get_user_data(e));
    if (!a) return;
    if (!g_core.app().isHtmlDocument() && !a->onclick.empty()) {
        if (g_onclick_handler) g_onclick_handler(a->onclick.c_str());
        return;
    }
    if (a->href.empty() || UI::Dom::defaultPrevented(e)) return;  // a listener kept the link from going
    if (g_core.app().viewport) {
        UI::WebView::follow(a->href);
        return;
    }
    if (a->href[0] == '#') {  // in-page anchor: scroll to the element with that id
        if (lv_obj_t* target = g_core.get(a->href.c_str() + 1)) lv_obj_scroll_to_view_recursive(target, LV_ANIM_ON);
        return;
    }
    if (g_core.app().isHtmlDocument())
        return;  // A relative URL is never a TelaOS navigation command.
    if (a->href.find("://") != P::String::npos) {
        LOG_I(Log::UI, "html: external link not opened on the watch: %s", a->href.c_str());
        return;
    }
    navigate(a->href.c_str());
}

void onActionDelete(lv_event_t* e) {
    P::Deleter<Action>{}(static_cast<Action*>(lv_event_get_user_data(e)));
}

[[gnu::noinline]] void makeClickable(lv_obj_t* o, const P::String& href, const P::String& onclick) {
    if (href.empty() && onclick.empty()) return;
    // A page can retain hundreds of these pairs, even for short inline strings.
    auto action = P::create<Action>(Action{href, onclick});
    if (!action)
        return;
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(o, onActionClick, LV_EVENT_CLICKED, action.get());
    lv_obj_add_event_cb(o, onActionDelete, LV_EVENT_DELETE, action.release());
}

// ============ Global attributes: id, class, style, dir, hidden, visible, onclick ============

// The direction an element gets: its own dir= or the one it inherits from its parent
bool rtlIn(const TagRef& t, lv_obj_t* parent) {
    const P::String d = lower(attr(t, "dir"));
    if (d == "rtl" || d == "ltr") return d == "rtl";
    return lv_obj_get_style_base_dir(parent, LV_PART_MAIN) == LV_BASE_DIR_RTL;
}


[[gnu::noinline]] P::String applyGlobal(const TagRef& t, lv_obj_t* o, const char* tplText = nullptr) {
    P::String id = attr(t, "id");
    P::String cls = attr(t, "class");
    P::String style = attr(t, "style");
    P::String vis = attr(t, "visible");
    if (g_core.app().isHtmlDocument() && has(t, "align")) {
        const auto align = lower(attr(t, "align"));
        if (align == "center")
            lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, 0);
        else if (align == "right")
            lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_RIGHT, 0);
        else if (align == "left")
            lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_LEFT, 0);
    }
    if (t.name[0] != '#') {  // a run of text ("#text") is not an element: no selector reaches it, not even *
        Widget{o}.applyCss(t.name.c_str(), id.c_str(), cls.c_str(), rawAttrs(t), style);  // style sheets, then style=""
    }
    applyDir(o, attr(t, "dir").c_str());
    if (has(t, "hidden")) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    if (!is(t.name, "a")) makeClickable(o, "", attr(t, "onclick"));

    const bool bindings = !g_core.app().isHtmlDocument();
    const bool dynVis = bindings && vis.find('{') != P::String::npos;
    const bool dynText = bindings && tplText && std::string_view(tplText).find('{') != std::string_view::npos;
    if (!id.empty() || dynVis || dynText) {
        if (id.empty()) id = autoId();
        ElementDesc ed;
        ed.id = id.c_str();
        ed.obj = o;
        ed.visibleBind = dynVis ? vis.c_str() : nullptr;
        ed.tpl = dynText ? tplText : nullptr;
        g_core.app().addElement(ed);
    }
    return id;
}

// ============ Inline segment: runs of text + atoms → one text object ============

// The fieldset being rendered, and its rendered legend: the first <legend> right in it, which a
// browser draws on its top border (legendOnBorder)
struct Fieldset {
    lv_obj_t* box = nullptr;
    lv_obj_t* legend = nullptr;
};

struct LayoutContext {
    bool pre = false;
    LessThan mode = LessThan::Source;
    int listDepth = 0;
    Fieldset* fieldset = nullptr;  // borrowed only while rendering this subtree
};

constexpr LayoutContext defaultContext{};

// h1 … h6: a browser's margin above and below, in hundredths of the heading's own font
constexpr uint8_t kHeadingMargin[] = {67, 83, 100, 133, 167, 233};

// A browser's margin above and below an element (its style sheet), in hundredths of its font
uint8_t uaMargin(std::string_view n, bool inList) {
    static constexpr const char* kOneEm[] = {"p", "blockquote", "figure", "pre", "xmp", "listing", "plaintext"};
    static constexpr const char* kLists[] = {"ul", "ol", "menu", "dir", "dl"};
    if (oneOf(n, kOneEm)) return 100;
    if (n.size() == 2 && n[0] == 'h' && n[1] >= '1' && n[1] <= '6') return kHeadingMargin[n[1] - '1'];
    if (oneOf(n, kLists)) return inList ? 0 : 100;  // a list in a list has none
    if (is(n, "hr")) return 50;
    return 0;
}

// A heading's font size as a browser works it out (h6: 10.72px in 16px text), if o still has the
// font the watch draws that size with (12px): CSS gave it no other; else 0
float headingEm(lv_obj_t* o, float em) {
    const int drawn = UI::Font::sizeOf(lv_obj_get_style_text_font(o, LV_PART_MAIN));
    return em > 0 && drawn == UI::Font::sizeOf(Font::get(static_cast<int>(em), true)) ? em : 0;
}

// o's own margins: those the page's CSS gave it (CSS writes them before this layer sees the
// element), or else a browser's
void ownMargins(lv_obj_t* o, Margin& m) {
    m.em = headingEm(o, m.em);
    const float font = m.em > 0 ? m.em : static_cast<float>(UI::Font::sizeOf(lv_obj_get_style_text_font(o, LV_PART_MAIN)));
    for (int s : {kAbove, kBelow}) {
        lv_style_value_t v;
        const bool css = lv_obj_get_local_style_prop(o, kMarginProp[s], &v, LV_PART_MAIN) == LV_STYLE_RES_FOUND;
        if (s == kAbove)
            m.defaultTop = !css && m.ua[s] != 0;
        const float exact = m.ua[s] * font / 100;
        m.own[s] = static_cast<int16_t>(css ? v.num : static_cast<int>(exact + 0.5f));
        // BAX pages keep their independently rounded widget margins.
        const bool fractional = !css && g_core.app().isHtmlDocument();
        m.fraction[s] = fractional ? std::lround((exact - m.own[s]) * UI::kLineUnits) : 0;
    }
}

// o, new in box: its margins (under its address: what was there before is gone)
[[gnu::noinline]] void noteObj(lv_obj_t* box, lv_obj_t* o, uint8_t above, uint8_t below, float em = 0, bool keep = false,
                              bool html = true) {
    Margin m;
    m.ua[kAbove] = above;
    m.ua[kBelow] = below;
    m.em = em;
    m.keep = keep;
    m.text = html && lv_obj_check_type(o, &lv_label_class);
#if LV_USE_SPAN
    m.text = m.text || (html && lv_obj_check_type(o, &lv_spangroup_class));
#endif
    ownMargins(o, m);
    boxes.margins(box).kids[o] = m;
}

// An HTML div remains a block even when it contains no text and the
// builder has created a plain TelaOS container without a flow layout.
bool htmlDiv(std::string_view name) {
    return is(name, "div") && g_core.app().isHtmlDocument();
}

// The objects an element made in box, from child `from` on: the first takes a browser's margin
// above, the last the one below. <body>, <html>: their content went into the box itself
[[gnu::noinline]] void noteBlock(const TagRef& t, lv_obj_t* box, uint32_t from, const LayoutContext& ctx) {
    if (is(t.name, "body") || is(t.name, "html")) return;
    const uint32_t n = lv_obj_get_child_count(box);
    const uint8_t ua = uaMargin(t.name, ctx.listDepth > 0);
    const std::string_view name = t.name;
    const bool heading = name.size() == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6';
    const float em = heading ? static_cast<float>(UI::Font::sizeOf(lv_obj_get_style_text_font(box, LV_PART_MAIN))) *
                                   kHeadingEm[name[1] - '1']
                             : 0;
    const bool htmlTable = is(t.name, "table") && isHtmlTable(rawAttrs(t));
    const bool tela = !info(t.name) && !htmlTable && !htmlDiv(t.name);
    for (uint32_t i = from; i < n; ++i) {
        lv_obj_t* const o = lv_obj_get_child(box, static_cast<int32_t>(i));
        // Parsing descendants can trigger layout before this tag closes.
        // collapse() has already saved the authored margins and written
        // the used ones into LVGL. Reading those back loses the next gap.
        if (htmlDiv(t.name) && boxes.contains(o)) {
            auto& kids = boxes.margins(box).kids;
            const auto prior = kids.find(o);
            if (prior != kids.end() && !prior->second.keep)
                continue;
        }
        noteObj(box, o, i == from ? ua : 0, i + 1 == n ? ua : 0, em, tela && !boxes.contains(o), !tela);
    }
}

// Inside a list: a list there has no margins
int listDepthOf(lv_obj_t* box) {
    int depth = 0;
    for (lv_obj_t* o = box; o; o = lv_obj_get_parent(o)) {
        const auto it = boxes.findMargins(o);
        if (it && it->list)
            ++depth;
    }
    return depth;
}

// A box whose children stack as blocks do: a flow box, flex in a column (not one CSS made a row
// or a grid: there each child keeps its margins)
bool stacks(lv_obj_t* o) {
    return boxes.contains(o) && lv_obj_get_style_layout(o, LV_PART_MAIN) == LV_LAYOUT_FLEX &&
           lv_obj_get_style_flex_flow(o, LV_PART_MAIN) == LV_FLEX_FLOW_COLUMN;
}

// The flow box that what comes out of box goes into; nullptr: none (the body, a cell, a dialog)
lv_obj_t* outerOf(lv_obj_t* box) {
    if (boxes.isRoot(box))
        return nullptr;
    lv_obj_t* const p = lv_obj_get_parent(boxes.ownerOf(box));
    return p && stacks(p) ? p : nullptr;
}

// Nothing between o's edge on side s and what is in it: no padding, no border; below, no height
// of its own either
bool openAt(lv_obj_t* o, int s) {
    const int pad = s == kAbove ? lv_obj_get_style_pad_top(o, LV_PART_MAIN) : lv_obj_get_style_pad_bottom(o, LV_PART_MAIN);
    const lv_border_side_t side = s == kAbove ? LV_BORDER_SIDE_TOP : LV_BORDER_SIDE_BOTTOM;
    const bool border = (lv_obj_get_style_border_side(o, LV_PART_MAIN) & side) && lv_obj_get_style_border_width(o, LV_PART_MAIN) > 0;
    return pad == 0 && !border && (s == kAbove || lv_obj_get_style_height(o, LV_PART_MAIN) == LV_SIZE_CONTENT);
}

// A child's margin on side s, joined with what comes out of its content there
int marginOf(const BoxMargins& bm, lv_obj_t* c, int s) {
    const auto k = bm.kids.find(c);
    const int own = k != bm.kids.end() ? k->second.own[s] : 0;
    const auto* child = boxes.findMargins(boxes.contentOf(c));
    return child && child->out[s] ? collapsed(own, child->in[s]) : own;
}

// A style written only when it changes: each write lays the box out again, and a 0 that is not
// there needs no room for it either (margins and paddings are not inherited: the object's own)
void setPx(lv_obj_t* o, lv_style_prop_t prop, int v) {
    if (lv_obj_get_style_prop(o, LV_PART_MAIN, prop).num == v) return;
    lv_style_value_t val;
    val.num = v;
    lv_obj_set_local_style_prop(o, prop, val, LV_PART_MAIN);
}

void updateLineBox(lv_obj_t* text, Margin& m);

#ifndef LVGL_MOCK_ENABLED
bool wrapBeside(lv_obj_t* row, int width, int height);
#else
bool wrapBeside(lv_obj_t*, int, int) { return false; }
#endif

// Only block floats have an independent content width. A percentage
// width already depends on the margins used by LVGL to place the box.
bool rightSidebar(lv_obj_t* child) {
    if (!lv_obj_has_flag(child, kFloatRight) || !stacks(child))
        return false;
    const auto width = lv_obj_get_style_width(child, 0);
    return UI::cssAutoFloat(child) || !LV_COORD_IS_PCT(width);
}

void distributeMargins(lv_obj_t* box, lv_obj_t* child, Margin& m, bool sidebar) {
    const bool left = lv_obj_has_flag(child, HtmlFlow::kAutoLeft);
    const bool right = lv_obj_has_flag(child, HtmlFlow::kAutoRight);
    // A block float without a declared width shrinks to its contents.
    // Save the specified left margin before right alignment consumes it.
    const bool automatic = UI::cssAutoFloat(child) && stacks(child);
    if ((sidebar || automatic) && !m.savedLeft) {
        const int start = lv_obj_get_style_margin_left(child, 0);
        m.floatLeft = std::clamp(start, -32767, 32767);
        m.savedLeft = true;
    }
    if (automatic) {
        const int rightMargin = lv_obj_get_style_margin_right(child, 0);
        const int available = lv_obj_get_content_width(box) - m.floatLeft - rightMargin;
        const int fit = shrinkToFit(child, available);
        if (fit > 0 && fit != lv_obj_get_style_width(child, 0))
            lv_obj_set_width(child, fit);
    }
    if (!left && !right)
        return;
    // LVGL derives a percentage width from the space after subtracting
    // margins. Feeding spare space back as margins would shrink it again.
    const auto width = lv_obj_get_style_width(child, LV_PART_MAIN);
    const bool relative = LV_COORD_IS_PCT(width);
    const bool floated = lv_obj_has_flag(child, HtmlFlow::kFloatRight);
    if (relative && !(left && (right || floated)))
        return;
    const auto before = lv_obj_get_style_margin_left(child, LV_PART_MAIN);
    const auto after = lv_obj_get_style_margin_right(child, LV_PART_MAIN);
    const int space = lv_obj_get_content_width(box) - lv_obj_get_width(child);
    const int room = relative ? std::max(0, space) : std::max(0, space - (left ? 0 : before) - (right ? 0 : after));
    const int x = left ? (right ? room / 2 : room) : 0;
    if (left && before != x)
        lv_obj_set_style_margin_left(child, x, LV_PART_MAIN);
    // Keep the sum zero for a percentage width. Only the leading margin
    // positions a child in a column, the trailing one restores its basis.
    const int trailing = relative ? -x : room - x;
    if ((right || relative) && after != trailing)
        lv_obj_set_style_margin_right(child, trailing, LV_PART_MAIN);
}

bool quirksMode(lv_obj_t* box) {
    for (auto* p = box; p; p = lv_obj_get_parent(p)) {
        const auto it = boxes.findMargins(p);
        if (it && it->quirksBody)
            return true;
    }
    return false;
}

// The used margins of box's children, written into them: flex adds a child's margin below to the
// next one's above, and that sum is the collapsed margin. The body's 8px margin joins its first
// and last child's: its padding takes them. true: what comes out of the box changed, the box
// around it needs its margins again
[[gnu::noinline]] bool collapse(lv_obj_t* box, bool laidOut = false) {
    BoxMargins& bm = boxes.margins(box);
    const bool root = boxes.isRoot(box);
    const bool block = stacks(box);
    lv_obj_t* const el = boxes.ownerOf(box);
    // the first child's margin above and the last one's below come out of the box only into a
    // block around it, through no padding or border, and not out of a box that scrolls or clips,
    // or one that grows: the box around keeps their margins off it (collapse below)
    auto* outer = outerOf(box);
    const bool may = block && outer && !UI::cssFloated(box) && !UI::cssFlexContainer(outer) && !UI::cssFlexContainer(box) &&
                     lv_obj_has_flag(box, LV_OBJ_FLAG_OVERFLOW_VISIBLE) &&
                     !lv_obj_has_flag(box, LV_OBJ_FLAG_SCROLLABLE) && lv_obj_get_style_flex_grow(el, LV_PART_MAIN) == 0;
    bool out[2];
    for (int s : {kAbove, kBelow}) out[s] = may && openAt(box, s) && (el == box || openAt(el, s));
    int16_t in[2] = {0, 0};
    bool defaultTop = false;
    const uint32_t n = lv_obj_get_child_count(box);
    lv_obj_t* last = nullptr;  // the block laid out last so far, its margin below not written yet
    bool first = true;
    int fraction = 0, belowFraction = 0;
    int below = 0;             // that margin: it joins the next one's above
    bool refreshOverflow = false;
    int floatHeight = 0, floatWidth = 0;
    int sideWidth = 0, sideHeight = 0, beforeSide = 0;
    for (uint32_t i = 0; i < n; ++i) {
        lv_obj_t* const c = lv_obj_get_child(box, static_cast<int32_t>(i));
        const auto r = bm.kids.emplace(c, Margin{});
        if (r.second) {  // one this layer did not make: a TelaOS widget (a <div> of text is a block)
            r.first->second.keep = !boxes.contains(c);
            ownMargins(c, r.first->second);
        }
        Margin& m = r.first->second;
        if (laidOut && m.text)
            updateLineBox(c, m);
        const bool sidebar = block && !m.keep && rightSidebar(c);
        if (laidOut && block && !m.keep) {
            const int32_t width = lv_obj_get_content_width(box);
            int32_t px;
            if (UI::cssMarginPx(c, 0, width, px))
                m.own[kAbove] = px;
            if (UI::cssMarginPx(c, 2, width, px))
                m.own[kBelow] = px;
            for (int side : {1, 3}) {
                if (!UI::cssMarginPx(c, side, width, px))
                    continue;
                // Keep percentage margins current without repeatedly writing
                // over the left margin that right-alignment will set below.
                if (side == 3 && (sidebar || UI::cssAutoFloat(c))) {
                    m.floatLeft = px;
                    m.savedLeft = true;
                    if (sidebar)
                        continue;
                }
                const int old = side == 1 ? lv_obj_get_style_margin_right(c, 0) : lv_obj_get_style_margin_left(c, 0);
                if (old == px)
                    continue;
                if (std::min(old, px) < -UI::kOverflowRoom)
                    refreshOverflow = true;
                if (side == 1)
                    lv_obj_set_style_margin_right(c, px, 0);
                else
                    lv_obj_set_style_margin_left(c, px, 0);
            }
        }
        if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN) || lv_obj_has_flag(c, LV_OBJ_FLAG_IGNORE_LAYOUT) ||
            lv_obj_has_flag(c, LV_OBJ_FLAG_FLOATING)) {
            if (laidOut && lv_obj_has_flag(c, LV_OBJ_FLAG_IGNORE_LAYOUT))
                UI::alignAbsolute(c);
            continue;
        }
        // An empty wrapper at the body edge adds no line in quirks mode.
        const bool firstBlock = first && block && !lv_obj_get_height(c);
        if (firstBlock && !m.own[kAbove] && !m.own[kBelow]) {
            const bool empty = !lv_obj_get_child_count(c) && lv_obj_get_style_height(c, 0) == LV_SIZE_CONTENT;
            if ((laidOut || empty) && quirksMode(box))
                continue;
        }
        // flex items in a row, a grid, a TelaOS widget: each keeps its own. One that grows too: flex
        // leaves the margins of a growing item out of the room it shares, so a margin put on it would
        // make a content-sized box taller each time it is laid out
        if (!block || m.keep || lv_obj_get_style_flex_grow(c, LV_PART_MAIN) > 0) {
            if (last) setPx(last, LV_STYLE_MARGIN_BOTTOM, below);  // flex adds it to c's
            last = nullptr;
            first = false;
            below = 0;
            belowFraction = 0;
            setPx(c, LV_STYLE_MARGIN_TOP, m.own[kAbove]);
            setPx(c, LV_STYLE_MARGIN_BOTTOM, m.own[kBelow]);
            continue;
        }
        if (laidOut)
            distributeMargins(box, c, m, sidebar);
        int above = marginOf(bm, c, kAbove);
        if (first) {
            // A heading's default margin can collapse through unpadded
            // wrappers to the body. Preserve an author's explicit margin.
            const auto nested = boxes.findMargins(boxes.contentOf(c));
            const bool inherited = nested && nested->defaultTop;
            const bool ua = m.defaultTop || (!m.own[kAbove] && inherited);
            if (bm.quirksBody && ua)
                above = 0;
            defaultTop = ua && out[kAbove];
        }
        // An empty block with no intervening border or padding has one
        // adjoining margin. Keep it pending until the next block.
        const auto height = lv_obj_get_style_height(c, 0);
        const bool autoOrZero = height == LV_SIZE_CONTENT || height == 0;
        const bool empty = autoOrZero && !lv_obj_get_child_count(c) && stacks(c) && !lv_obj_get_style_min_height(c, 0);
        if (empty && openAt(c, kAbove) && openAt(c, kBelow)) {
            below = collapsed(below, collapsed(above, marginOf(bm, c, kBelow)));
            setPx(c, LV_STYLE_MARGIN_TOP, 0);
            if (last)
                setPx(last, LV_STYLE_MARGIN_BOTTOM, 0);
            last = c;
            first = false;
            continue;
        }
        int reserve = 0;
        int offset = 0;
        bool beside = false;
        const bool rightFloat = laidOut && lv_obj_has_flag(c, kFloatRight);
        if (laidOut && (sideWidth || m.besideFloat)) {
            const int start = std::max(0, above - beforeSide);
            const int height = std::max(0, sideHeight - start);
            beside = wrapBeside(c, sideWidth, height);
            m.besideFloat = beside;
            if (beside) {
                // The preceding block's bottom margin is pending. Only
                // its border box and top margin already advance the row.
                offset = below - height;
                reserve = std::max<int>(0, height - lv_obj_get_height(c));
                floatHeight = floatWidth = 0;
            }
        }
        sideWidth = sideHeight = 0;
        if (laidOut && sidebar) {
            const int right = lv_obj_get_style_margin_right(c, 0);
            sideWidth = lv_obj_get_width(c) + m.floatLeft + right;
            sideHeight = lv_obj_get_height(c) + above + marginOf(bm, c, kBelow);
            beforeSide = below;
        }
        // A narrow block following a stack of right floats can sit to
        // their left. Only overlap when the whole box fits beside them.
        if (rightFloat) {
            floatHeight += lv_obj_get_height(c) + (first ? 0 : collapsed(below, above));
            floatWidth = std::max<int>(floatWidth, lv_obj_get_width(c));
        } else if (floatHeight) {
            const bool fits = floatWidth + lv_obj_get_width(c) <= lv_obj_get_content_width(box);
            if (fits) {
                above -= floatHeight + below;
                reserve = std::max<int>(0, floatHeight - lv_obj_get_height(c));
            }
            floatHeight = floatWidth = 0;
        }
        if (last) setPx(last, LV_STYLE_MARGIN_BOTTOM, 0);  // the one before: its margin is in c's
        if (first && !sidebar)
            in[kAbove] = static_cast<int16_t>(above);
        // Collapse before rounding. Two 0.67em margins around a 32px
        // heading occupy 42.88px, even though each snaps to 21px alone.
        int gap = !first ? collapsed(below, above) : (out[kAbove] || root) ? 0 : above;
        // A float's own margins do not collapse with adjacent blocks.
        if (sidebar)
            gap = below + above;
        if (beside)
            gap = offset;
        if (gap > 0) {
            const int top = above == m.own[kAbove] ? m.fraction[kAbove] : 0;
            fraction += above == below ? std::max(top, belowFraction) : above > below ? top : belowFraction;
        }
        const int half = UI::kLineUnits / 2;
        const int correction = fraction < 0 ? -((-fraction + half - 1) / UI::kLineUnits)
                                            : (fraction + half) / UI::kLineUnits;
        fraction -= correction * UI::kLineUnits;
        setPx(c, LV_STYLE_MARGIN_TOP, gap + correction);
        // Keep LVGL's integral advances within a label. Carry the difference
        // into the next block rather than accumulating a pixel per few lines.
        const bool natural = lv_obj_get_style_height(c, 0) == LV_SIZE_CONTENT;
        if (natural && m.text) {
            const int remainder = UI::lineRemainder(c);
            if (remainder) {
                const auto* font = lv_obj_get_style_text_font(c, 0);
                const int line = lv_font_get_line_height(font) + m.leading;
                const int body = lv_obj_get_content_height(c) + m.leading;
                if (line > 0 && body > 0)
                    fraction += (body / line) * remainder;
            }
        }
        below = marginOf(bm, c, kBelow) + reserve;
        belowFraction = below == m.own[kBelow] ? m.fraction[kBelow] : 0;
        last = c;
        first = false;
    }
    bm.remainder = fraction;
    if (refreshOverflow)
        lv_obj_refresh_ext_draw_size(box);
    // A list made entirely of floated items has no in-flow content.
    // Our synthetic row already reserves the floats' height inside a
    // floating wrapper. Its trailing margin starts at the row's top.
    if (last && UI::cssFloated(box) && below > 0) {
        const auto child = boxes.findMargins(last);
        if (child && child->floatedItems)
            below = std::max(0, below - lv_obj_get_height(last));
    }
    if (last) {  // the last child a block: its margin below comes out, or the box holds it
        in[kBelow] = static_cast<int16_t>(below);
        setPx(last, LV_STYLE_MARGIN_BOTTOM, (out[kBelow] || root) ? 0 : below);
    }
    if (bm.kids.size() > n) {  // children gone: their margins with them
        P::Map<const lv_obj_t*, Margin> live;
        for (uint32_t i = 0; i < n; ++i) {
            lv_obj_t* const c = lv_obj_get_child(box, static_cast<int32_t>(i));
            live[c] = bm.kids[c];
        }
        bm.kids.swap(live);
    }
    if (root) {  // the body's margin and its children's: one margin. A <div> in the flow has none of
                 // its own: its children's stay inside it
        const int own = hostsBody(lv_obj_get_parent(box)) ? kBodyPad : 0;
        setPx(box, LV_STYLE_PAD_TOP, collapsed(own, in[kAbove]));
        setPx(box, LV_STYLE_PAD_BOTTOM, collapsed(own, in[kBelow]));
    }
    const bool changed = in[0] != bm.in[0] || in[1] != bm.in[1] || out[0] != bm.out[0] || out[1] != bm.out[1];
    for (int s : {kAbove, kBelow}) {
        bm.in[s] = in[s];
        bm.out[s] = out[s];
    }
    const bool originChanged = bm.defaultTop != defaultTop;
    bm.defaultTop = defaultTop;
    return changed || originChanged;
}

// box and the boxes around it, outward, as long as what comes out of one changes
void collapseOut(lv_obj_t* box) {
    while (box && collapse(box)) box = outerOf(box);
}

// Flex laid a flow box out: its children may have changed (one shown, hidden, added, gone)
// LVGL adds line space only between lines. CSS also leaves half of it
// above the first baseline and half below the last, even for one line.
// Applying just the difference keeps CSS padding and explicit heights intact.
void setLeading(lv_obj_t* text, Margin& m, int32_t leading, int32_t above = 0) {
    if (leading == m.leading && above == m.leadingTop)
        return;
    const int32_t top = above - m.leadingTop;
    m.leadingTop = static_cast<int16_t>(above);
    const int32_t bottom = leading - m.leading - top;
    m.leading = static_cast<int16_t>(leading);
    if (top)
        lv_obj_set_style_pad_top(text, lv_obj_get_style_pad_top(text, 0) + top, 0);
    if (bottom)
        lv_obj_set_style_pad_bottom(text, lv_obj_get_style_pad_bottom(text, 0) + bottom, 0);
}

void updateLineBox(lv_obj_t* text, Margin& m) {
    const auto spacing = UI::cssLineSpacing(text, m.em);
    const int32_t leading = spacing.total;
#ifndef LVGL_MOCK_ENABLED
    if (lv_obj_get_style_text_line_space(text, 0) != leading) {
        lv_obj_set_style_text_line_space(text, leading, 0);
        m.adjustedSpace = true;
    }
#endif
    setLeading(text, m, leading, spacing.above);
}

void onFlowLayout(lv_event_t* e) {
    lv_obj_t* const box = static_cast<lv_obj_t*>(lv_event_get_user_data(e));
    if (!collapse(box, true))
        return;
    if (lv_obj_t* const outer = outerOf(box)) lv_obj_mark_layout_as_dirty(outer);
}

class Seg;
void walk(const char* p, const char* end, Seg& seg, const Style& st, bool inlineOnly);
void renderBlock(const TagRef& t, lv_obj_t* box, const LayoutContext& ctx);
bool isImageOnly(const TagRef& t, const char* name);
void renderAtom(const TagRef& t, lv_obj_t* parent);
void linkAtom(const TagRef& t, const Style& s, lv_obj_t* parent, const LayoutContext& ctx);

class Seg {
public:
    struct Item {
        enum Type : uint8_t { TEXT, BREAK, ATOM } type;
        P::String text;
        Style st;
        TagRef atom;
    };

    // owner: the text element this segment is (p, h1...): its attributes go on the text object
    Seg(lv_obj_t* box, const LayoutContext& ctx, const TagRef* owner = nullptr, TextLook look = {}, int font = 0)
        : box_(box), ctx_(ctx), owner_(owner), look_(look), runFont_(font) {}
    Seg(lv_obj_t*, LayoutContext&&, const TagRef* = nullptr, TextLook = {}, int = 0) = delete;

    lv_obj_t* box() const { return box_; }
    const LayoutContext& ctx() const { return ctx_; }
    const TextLook& look() const { return look_; }
    int runSize() const {
        if (runFont_ || !box_)
            return runFont_;
        return UI::Font::sizeOf(lv_obj_get_style_text_font(box_, 0));
    }
    bool empty() const { return items_.empty(); }
    P::Array<Item>& items() { return items_; }

    [[gnu::noinline]] void text(const char* s, const char* e, const Style& st) {
        P::String out;
        for (const char* p = s; p < e;) {
            if (*p == '&') {
                const size_t before = out.size();
                p = decodeEntity(p, e, out);
                const bool space = out.size() == before + 1 && isspace(static_cast<unsigned char>(out.back()));
                if (space && !ctx_.pre) {
                    out.pop_back();
                    if (!lastSpace_)
                        out += ' ';
                }
                lastSpace_ = space;
                continue;
            }
            if (!ctx_.pre && isspace(static_cast<unsigned char>(*p))) {
                if (!lastSpace_) out += ' ';
                lastSpace_ = true;
                ++p;
                continue;
            }
            if (ctx_.pre && *p == '\t') {
                out += "    ";
                ++p;
                continue;
            }
            out += *p++;
            lastSpace_ = ctx_.pre ? (out.back() == '\n') : false;
        }
        push(out, st);
    }

    // Text as it is shown, entities decoded and spaces collapsed (<bdo> puts its reversed text here)
    void shown(const P::String& out, const Style& st) {
        push(out, st);
        if (!out.empty() && !ctx_.pre) lastSpace_ = out.back() == ' ';
    }
    // A segment read on behalf of `o` (<bdo>): spaces collapse across the boundary as in `o`
    void continueAfter(const Seg& o) { lastSpace_ = o.lastSpace_; }

    [[gnu::noinline]] void lineBreak() {
        trimTail();
        items_.push_back(Item{Item::BREAK, "\n", {}, {}});
        lastSpace_ = true;
    }

    [[gnu::noinline]] void atom(const TagRef& t) {
        items_.push_back(Item{Item::ATOM, "", {}, t});
        lastSpace_ = false;
    }

    [[gnu::noinline]] void flush();

private:
    void push(const P::String& out, const Style& st) {
        if (out.empty()) return;
        if (!items_.empty() && items_.back().type == Item::TEXT && items_.back().st.same(st)) {
            items_.back().text += out;
        } else {
            items_.push_back(Item{Item::TEXT, out, st, {}});
        }
    }
    void trimTail() {
        while (!items_.empty() && items_.back().type == Item::TEXT) {
            P::String& s = items_.back().text;
            while (!s.empty() && s.back() == ' ') s.pop_back();
            if (!s.empty()) break;
            items_.pop_back();
        }
    }
    P::String plainText() const {
        P::String s;
        for (const auto& it : items_) s += it.text;
        return s;
    }
    void decorate(lv_obj_t* o) {  // look + owner attributes on the created text object
        applyLook(o, look_);
        if (owner_) applyGlobal(*owner_, o);
    }
    void asLabel();
    void asSpans();
    void asWords();

    lv_obj_t* box_;
    const LayoutContext& ctx_;  // shared by all runs at this depth
    const TagRef* owner_;
    TextLook look_;
    int runFont_;
    P::Array<Item> items_;
    bool lastSpace_ = true;
};

lv_obj_t* newTextLabel(lv_obj_t* parent, const char* text) {
    lv_obj_t* l = lv_label_create(parent);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_label_set_text(l, text);
    return l;
}

void Seg::flush() {
    trimTail();
    while (!items_.empty() && items_.front().type == Item::BREAK) items_.erase(items_.begin());
    if (items_.empty()) {
        lastSpace_ = true;
        return;
    }
    bool atoms = false, formatted = false, lineMetrics = false;
    int links = 0;
    const Style* lastLink = nullptr;
    for (const auto& it : items_) {
        if (it.type == Item::ATOM) atoms = true;
        if (it.type != Item::TEXT) continue;
        if (!it.st.plain()) formatted = true;
        const bool customMetrics = it.st.middle || it.st.shift || it.st.lineHeight != kInheritLineHeight;
        if (customMetrics)
            lineMetrics = true;
        if (it.st.link() && !(lastLink && lastLink->same(it.st))) ++links;
        lastLink = it.st.link() ? &it.st : nullptr;
    }
    const uint32_t from = box_ ? lv_obj_get_child_count(box_) : 0;
    // A label can only wrap to a constant width. Only split plain
    // paragraphs into words when there is a float to flow around.
    const bool paragraph = from && owner_ && is(owner_->name, "p") && !ctx_.pre && g_core.app().isHtmlDocument();
    auto* previous = paragraph ? lv_obj_get_child(box_, -1) : nullptr;
    const bool beside = previous && rightSidebar(previous);
    // LVGL spans share a baseline and a single line spacing.
    if (atoms || links >= 2 || lineMetrics || beside)
        asWords();
    else if (!formatted) asLabel();
    else asSpans();
    items_.clear();
    if (box_ && boxes.contains(box_)) {  // a line: no block (a <p> is, noteBlock says so)
        for (uint32_t i = from; i < lv_obj_get_child_count(box_); ++i) {
            noteObj(box_, lv_obj_get_child(box_, static_cast<int32_t>(i)), 0, 0, 0, true);
        }
    }
    lastSpace_ = true;
}

// Plain text: one wrapped label; {var} stays live through the TelaOS binding mechanism
void Seg::asLabel() {
    P::String text = plainText();
    const bool dyn = !g_core.app().isHtmlDocument() && text.find('{') != P::String::npos;
    P::String shown = dyn ? render_template(text.c_str()) : text;
    lv_obj_t* l = newTextLabel(box_, shown.c_str());
    applyLook(l, look_);
    if (owner_) {
        applyGlobal(*owner_, l, dyn ? text.c_str() : nullptr);
    } else if (dyn) {
        TagRef none;  // anonymous text run: registered only to keep its {var} live
        none.name = "#text";
        none.astart = none.aend = "";
        applyGlobal(none, l, text.c_str());
    }
    for (const auto& it : items_) {  // mock LVGL falls back here from spans: keep the link
        if (it.type == Item::TEXT && it.st.link()) {
            makeClickable(l, it.st.href, it.st.onclick);
            break;
        }
    }
}

#if LV_USE_SPAN
// Room for what a glyph draws past its line — an accent above the first line, a descender below the
// last — as LVGL gives a label: a quarter of the tallest line of the spans. Lines are a browser's
// (scripts/make_fonts.py lines), and a browser does not cut the glyphs that stick out of them either
void glyphRoom(lv_event_t* e) {
    lv_obj_t* sg = lv_event_get_current_target_obj(e);
    int32_t line = lv_font_get_line_height(lv_obj_get_style_text_font(sg, LV_PART_MAIN));
    const uint32_t n = lv_spangroup_get_span_count(sg);
    for (uint32_t i = 0; i < n; ++i) {
        lv_span_t* span = lv_spangroup_get_child(sg, static_cast<int32_t>(i));
        lv_style_value_t v;
        if (span && lv_style_get_prop(lv_span_get_style(span), LV_STYLE_TEXT_FONT, &v) == LV_STYLE_RES_FOUND && v.ptr) {
            line = std::max(line, lv_font_get_line_height(static_cast<const lv_font_t*>(v.ptr)));
        }
    }
    lv_event_set_ext_draw_size(e, line / 4);
}

// Refreshing LV_SPAN_MODE_BREAK resets height to LV_SIZE_CONTENT. A paragraph
// with an explicit CSS height still occupies that space after its text changes.
void refreshSpans(lv_obj_t* sg) {
    const int32_t height = lv_obj_get_style_height(sg, LV_PART_MAIN);
    lv_spangroup_refr_mode(sg);
    if (height != LV_SIZE_CONTENT)
        lv_obj_set_height(sg, height);
    lv_obj_refresh_ext_draw_size(sg);
}

void fillSpans(lv_obj_t* sg, const P::Array<Seg::Item>& items) {
    while (lv_spangroup_get_span_count(sg) > 0) lv_spangroup_delete_span(sg, lv_spangroup_get_child(sg, 0));
    for (const auto& it : items) {
        if (it.type == Seg::Item::ATOM || it.text.empty()) continue;
        lv_span_t* span = lv_spangroup_new_span(sg);
        lv_span_set_text(span, it.text.c_str());
        lv_style_t* s = lv_span_get_style(span);
        if (it.st.color != kInherit) lv_style_set_text_color(s, lv_color_hex(it.st.color));
        if (it.st.opa < LV_OPA_COVER) lv_style_set_text_opa(s, it.st.opa);
        if (const lv_font_t* f = runFont(it.st, lv_obj_get_style_text_font(sg, LV_PART_MAIN))) {
            lv_style_set_text_font(s, f);
        }
        if (it.st.decor) {
            lv_style_set_text_decor(s, static_cast<lv_text_decor_t>(
                                           ((it.st.decor & kUnderline) ? LV_TEXT_DECOR_UNDERLINE : 0) |
                                           ((it.st.decor & kStrike) ? LV_TEXT_DECOR_STRIKETHROUGH : 0)));
        }
    }
    refreshSpans(sg);
}
#endif

// Formatted text: spans in one spangroup (mock LVGL has no spans: plain label there)
void Seg::asSpans() {
#if LV_USE_SPAN
    lv_obj_t* sg = lv_spangroup_create(box_);
    lv_obj_add_event_cb(sg, glyphRoom, LV_EVENT_REFR_EXT_DRAW_SIZE, nullptr);
    lv_obj_set_width(sg, lv_pct(100));
    lv_spangroup_set_mode(sg, LV_SPAN_MODE_BREAK);
    // The look and the element's CSS first: a run that is only bold (<b> in <h1>) takes the size of
    // the font the spangroup ends up with
    decorate(sg);
    // Live {var} inside formatted text: spans are rebuilt from the element source on change
    const bool dynamic = owner_ && !g_core.app().isHtmlDocument();
    const bool live = dynamic && memchr(owner_->cstart, '{', owner_->cend - owner_->cstart);
    if (live) {
        const P::String tpl(owner_->cstart, owner_->cend - owner_->cstart);
        // A live binding outlives the fieldset. Its generated text needs a fresh scan.
        const LayoutContext ctx{ctx_.pre, LessThan::Source, ctx_.listDepth};
        auto fill = [sg, ctx](const P::String& rendered) {
            UI::Dom::Pause again;  // its <b>, <a>... are recorded once, by the walk that read it first
            Seg tmp(nullptr, ctx);
            walk(rendered.c_str(), rendered.c_str() + rendered.size(), tmp, plainStyle(), true);
            fillSpans(sg, tmp.items());
        };
        fill(render_template(tpl.c_str()));  // in the page's build: the scopes of the paragraph are open
        auto elem = P::create<UI::Element>();
        elem->id = autoId();
        elem->w.handle = sg;
        elem->tpl = tpl;
        // later, when a {var} changes, the page is built: its rules see the paragraph's ancestors
        // again (#now span, .card b), as they did
        elem->updateFn = [sg, fill](const P::String& rendered) {
            UI::Dom::Pause again;  // the scopes opened again are elements already recorded
            UI::Dom::inScopesOf(sg, [&fill, &rendered] { fill(rendered); });
        };
        g_core.app().elements.push_back(std::move(elem));
    } else {
        fillSpans(sg, items_);
    }
    for (const auto& it : items_) {  // one link in the paragraph: the paragraph is the link
        if (it.type == Item::TEXT && it.st.link()) {
            makeClickable(sg, it.st.href, it.st.onclick);
            break;
        }
    }
#else
    asLabel();
#endif
}

// End of the word of `text` that starts at i: past its space. A {var} stays in one word: the
// word keeps its template and stays live, whatever the value holds.
size_t wordEnd(const P::String& text, size_t i) {
    while (i < text.size()) {
        const char c = text[i++];
        if (c == ' ') return i;  // keep the space
        if (c == '{') {
            const size_t close = text.find_first_of("} ", i);
            if (close != P::String::npos && text[close] == '}') i = close + 1;
        }
    }
    return text.size();
}

// Where a row of words puts its words, as text-align puts a browser's line box: at the start,
// the middle or the end. rtl: the row's line runs right to left, its start is at the right
void placeWords(lv_obj_t* row, bool rtl) {
    lv_flex_align_t place = rtl ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START;
    switch (lv_obj_get_style_text_align(row, LV_PART_MAIN)) {  // the element's or inherited, as in CSS
        case LV_TEXT_ALIGN_CENTER: place = LV_FLEX_ALIGN_CENTER; break;
        case LV_TEXT_ALIGN_RIGHT: place = LV_FLEX_ALIGN_END; break;
        case LV_TEXT_ALIGN_LEFT: place = LV_FLEX_ALIGN_START; break;
        default: break;
    }
    // A shrink-to-fit line has no spare space. End alignment would
    // subtract the first item's margin from the measured content width.
    if (!rtl && lv_obj_get_style_width(row, 0) == LV_SIZE_CONTENT)
        place = LV_FLEX_ALIGN_START;
    if (lv_obj_get_style_flex_main_place(row, LV_PART_MAIN) != place) {  // else: its own change calls back
        lv_obj_set_style_flex_main_place(row, place, LV_PART_MAIN);
    }
}

// The spaces between two widgets of a row of words, as a margin: the first one's on its right, or
// the second one's on its left where the first is as wide as a share of the line (LVGL takes a
// margin off a width in %). After one as wide as the line, none: the line breaks after it, and a
// browser's space at a break is gone
void gapBetween(lv_obj_t* first, lv_obj_t* second, int32_t space) {
    if (!first || !space)
        return;
    const int32_t width = lv_obj_get_style_width(first, LV_PART_MAIN);
    const bool firstShares = LV_COORD_IS_PCT(width);
    const bool secondShares = LV_COORD_IS_PCT(lv_obj_get_style_width(second, LV_PART_MAIN));
    const bool limited = lv_obj_get_style_max_width(first, LV_PART_MAIN) != LV_COORD_MAX;  // max-width
    const bool wholeLine = firstShares && LV_COORD_GET_PCT(width) >= 100 && !limited;
    if (!firstShares) {
        lv_obj_set_style_margin_right(first, lv_obj_get_style_margin_right(first, LV_PART_MAIN) + space, LV_PART_MAIN);
    } else if (!wholeLine && !secondShares) {
        lv_obj_set_style_margin_left(second, lv_obj_get_style_margin_left(second, LV_PART_MAIN) + space, LV_PART_MAIN);
    }
}

#if !defined(LVGL_MOCK_ENABLED)
// ---- The baseline of a line ----
//
// A browser lines up the words and the widgets of a line on their baselines (vertical-align:
// baseline) and makes the line as high as what goes above the baseline and below it, its font's
// too (the strut); a word of sup or sub sits off the baseline, and its line makes room for it;
// the lines touch. LVGL's flex row puts every item at the top of its line (cross place START).
// After each layout of a row of words, lineUpRow lines its lines up by the margins above and below
// their items. A word in the row's font is in its place already: at the top of its line, its
// baseline is the strut's. What rises above it goes up, by a margin above less than its own, even
// below 0; the line before makes room for that (its items' margins below), the first line's row its
// padding on top. So the words, most of a line, keep no style of theirs. Margins above and below
// move nothing along a line: the next layout keeps the lines as they are, and finds nothing to
// change.

struct OwnMargins {
    lv_obj_t* obj;
    int32_t top, bottom;        // its own, before a line took them over
    int32_t setTop, setBottom;  // what the line set: other margins are new own ones (CSS, a script)
    int32_t shift;              // baseline offset in fifteenths of a pixel
};
// What lining up took over in a row of words: its items' margins and its own padding on top
struct LinedRow {
    P::Array<OwnMargins> items;
    int32_t padTop = 0, setPadTop = 0;  // the row's own, and what its first line set
    uint32_t clearAfter = 0;  // number of words before the full-width line
    int32_t clearance = 0;
    bool padded = false;
};

// Keep the margins we changed until the row disappears. Only the count of
// repeated layouts expires at the next LVGL timer pass.
class LineLayout {
public:
    LinedRow& state(const lv_obj_t* row) { return rows[row]; }
    bool hasState(const lv_obj_t* row) const { return rows.count(row) != 0; }

    bool limitReached(const lv_obj_t* row) const {
        const auto count = attempts.find(row);
        return count != attempts.end() && count->second >= limit;
    }

    void finish(const lv_obj_t* row, const LinedRow& line, bool changed) {
        if (line.items.empty() && !line.padded && !line.clearAfter)
            rows.erase(row);
        if (!changed)
            return;
        if (!resetPending) {
            resetPending = true;
            lv_async_call([](void* data) {
                auto* self = static_cast<LineLayout*>(data);
                self->attempts.clear();
                self->resetPending = false;
            }, this);
        }
        if (++attempts[row] == limit)
            LOG_W(Log::UI, "html: a line of words did not settle in %d layouts, left as it is", limit);
    }

    void remove(const lv_obj_t* row) {
        rows.erase(row);
        attempts.erase(row);
    }

private:
    static constexpr uint8_t limit = 8;
    P::Map<const lv_obj_t*, LinedRow> rows;
    P::Map<const lv_obj_t*, uint8_t> attempts;
    bool resetPending = false;
};

LineLayout& lineLayout = *P::create<LineLayout>().release();

// The ascent of a font: its baseline from the top of its line
int32_t ascentOf(const lv_font_t* f) { return f ? lv_font_get_line_height(f) - f->base_line : 0; }

void onWordsRow(lv_event_t* e);

// A row of words (asWords), in a line of another one: a <label> with a field in it
bool isWordsRow(lv_obj_t* o) {
    for (uint32_t i = 0; i < lv_obj_get_event_count(o); ++i) {
        const lv_event_cb_t cb = lv_event_dsc_get_cb(lv_obj_get_event_dsc(o, i));
        if (cb == onWordsRow)
            return true;
    }
    return false;
}

// Keep LVGL's normal wrapping below a right float. Only the leading
// lines need earlier breaks. Measure their words without using the
// positions from the last layout, so the breaks also survive a resize.
bool wrapBeside(lv_obj_t* row, int width, int height) {
    if (!isWordsRow(row))
        return false;
    const auto count = lv_obj_get_child_count(row);
    const int room = lv_obj_get_content_width(row) - width;
    const int gap = lv_obj_get_style_pad_column(row, 0);
    const auto* font = lv_obj_get_style_text_font(row, 0);
    const int line = std::max(1, lv_font_get_line_height(font) + UI::cssLineSpacing(row).total);
    bool eligible = width > 0 && room > 0 && height > 0 && count &&
                    lv_obj_get_style_flex_main_place(row, 0) == LV_FLEX_ALIGN_START;
    for (uint32_t i = 0; eligible && i < count; ++i) {
        auto* child = lv_obj_get_child(row, i);
        const bool out = lv_obj_has_flag(child, LV_OBJ_FLAG_HIDDEN) || lv_obj_has_flag(child, LV_OBJ_FLAG_IGNORE_LAYOUT) ||
                         lv_obj_has_flag(child, LV_OBJ_FLAG_FLOATING);
        eligible = !out && lv_obj_check_type(child, &lv_label_class) && lv_obj_get_width(child) > 0;
    }

    bool changed = false;
    int used = 0, y = 0, clearance = 0;
    uint32_t clearAfter = 0;
    for (uint32_t i = 0; i < count; ++i) {
        auto* word = lv_obj_get_child(row, i);
        bool wrap = false;
        if (eligible && y < height) {
            const int advance = lv_obj_get_width(word) + lv_obj_get_style_margin_left(word, 0) +
                                lv_obj_get_style_margin_right(word, 0);
            if (used && used + gap + advance > room) {
                wrap = true;
                used = 0;
                y += line;
            }
            // An unbreakable word can be wider than the space beside the
            // float. Continue it at full width immediately below the float.
            if (advance > room && y < height) {
                if (!i)
                    eligible = false;
                else {
                    clearAfter = i;
                    clearance = height - y;
                    y = height;
                }
            }
            used += (used ? gap : 0) + advance;
        }
        if (lv_obj_has_flag(word, LV_OBJ_FLAG_FLEX_IN_NEW_TRACK) == wrap)
            continue;
        if (wrap)
            lv_obj_add_flag(word, LV_OBJ_FLAG_FLEX_IN_NEW_TRACK);
        else
            lv_obj_clear_flag(word, LV_OBJ_FLAG_FLEX_IN_NEW_TRACK);
        changed = true;
    }
    if (clearAfter || lineLayout.hasState(row)) {
        auto& lined = lineLayout.state(row);
        changed |= lined.clearAfter != clearAfter || lined.clearance != clearance;
        lined.clearAfter = clearAfter;
        lined.clearance = clearance;
    }
    if (changed)
        lv_obj_mark_layout_as_dirty(row);
    return eligible;
}

// Where a browser puts the baseline of an item of a line, from the top of its border box. A word,
// a run of formatted words: their font's. A field, a list, a button: their text's; a row of words:
// its first line's. A box and a range: their bottom. progress and meter: 0.2em above their bottom
// (a browser's style sheet has them 0.2em lower). A textarea (it scrolls, as an inline-block with
// overflow), a picture and any other widget: their margin's bottom
int32_t baselineOf(lv_obj_t* o, int32_t bottomMargin, int32_t em) {
    const int32_t h = lv_obj_get_height(o);
    lv_area_t box;
    lv_obj_get_coords(o, &box);
    if (lv_obj_check_type(o, &lv_label_class))
        return ascentOf(lv_obj_get_style_text_font(o, LV_PART_MAIN));
    if (lv_obj_check_type(o, &lv_spangroup_class)) {  // its spans are of its size: its font's
        return lv_obj_get_style_pad_top(o, LV_PART_MAIN) + lv_obj_get_style_border_width(o, LV_PART_MAIN) +
               ascentOf(lv_obj_get_style_text_font(o, LV_PART_MAIN));
    }
    if (isWordsRow(o)) {  // its first item's: the first line is lined up already (LVGL lays out children first)
        for (uint32_t i = 0; i < lv_obj_get_child_count(o); ++i) {
            lv_obj_t* c = lv_obj_get_child(o, static_cast<int32_t>(i));
            const bool item = !lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN) && lv_obj_get_height(c) > 0;
            if (!item)
                continue;
            lv_area_t at;
            lv_obj_get_coords(c, &at);
            return at.y1 - box.y1 + baselineOf(c, lv_obj_get_style_margin_bottom(c, LV_PART_MAIN), em);
        }
    }
    if (lv_obj_check_type(o, &lv_slider_class))
        return h;
    if (lv_obj_check_type(o, &lv_bar_class))
        return h - (em * 2 + 5) / 10;
    if (lv_obj_has_class(o, &lv_checkbox_class)) {
        const char* text = lv_checkbox_get_text(o);
        if (!text || !*text)  // an HTML box
            return h;
        return lv_obj_get_style_pad_top(o, LV_PART_MAIN) + lv_obj_get_style_border_width(o, LV_PART_MAIN) +
               ascentOf(lv_obj_get_style_text_font(o, LV_PART_MAIN));
    }
    if (lv_obj_check_type(o, &lv_textarea_class)) {
        if (!lv_textarea_get_one_line(o))  // a textarea scrolls: a browser has its margin's bottom
            return h + bottomMargin;
        lv_area_t text;
        lv_obj_get_coords(lv_textarea_get_label(o), &text);
        return text.y1 - box.y1 + ascentOf(lv_obj_get_style_text_font(o, LV_PART_MAIN));
    }
    if (lv_obj_check_type(o, &lv_dropdown_class)) {
        return lv_obj_get_style_pad_top(o, LV_PART_MAIN) + lv_obj_get_style_border_width(o, LV_PART_MAIN) +
               ascentOf(lv_obj_get_style_text_font(o, LV_PART_MAIN));
    }
    if (lv_obj_check_type(o, &lv_button_class)) {  // its text's: a label, or words of HTML in it
        for (uint32_t i = 0; i < lv_obj_get_child_count(o); ++i) {
            lv_obj_t* c = lv_obj_get_child(o, static_cast<int32_t>(i));
            const bool text = lv_obj_check_type(c, &lv_label_class) || lv_obj_check_type(c, &lv_spangroup_class);
            if (!text)
                continue;
            lv_area_t at;
            lv_obj_get_coords(c, &at);
            return at.y1 - box.y1 + baselineOf(c, 0, em);
        }
    }
    return h + bottomMargin;
}

// How far an item is moved off its place (translate_y: px or a share of its height, as flex has it)
int32_t movedBy(lv_obj_t* o) {
    const int32_t ty = lv_obj_get_style_translate_y(o, LV_PART_MAIN);
    if (LV_COORD_IS_PCT(ty))
        return lv_obj_get_height(o) * LV_COORD_GET_PCT(ty) / 100;
    return ty;
}

constexpr size_t kNone = SIZE_MAX;

// An item of a line of words
struct LineItem {
    lv_obj_t* obj;
    int32_t top, bottom;  // its own margins
    int32_t base, h;      // its baseline from its top, its height
    int32_t shift;        // baseline offset in fifteenths of a pixel
    size_t kept;          // its own margins in LinedRow::items, or kNone
    bool placed;          // a word on the strut: in its place at the top of its line
};

// A line of a row of words: items [first, end), as high as `above` + `below` its baseline. rise:
// how far its top is above the top of its track, where flex puts its words on the strut
struct Line {
    size_t first, end;
    int32_t above, below, rise;
};

// The item `o` of a line, with its own margins (lined: what a line set them to was ours)
LineItem lineItem(lv_obj_t* o, const LinedRow& lined, const lv_font_t* font) {
    LineItem it{o, lv_obj_get_style_margin_top(o, LV_PART_MAIN), lv_obj_get_style_margin_bottom(o, LV_PART_MAIN), 0,
                lv_obj_get_height(o), 0, kNone, false};
    for (size_t k = 0; k < lined.items.size(); ++k) {
        if (lined.items[k].obj == o)
            it.kept = k;
    }
    if (it.kept != kNone) {
        const OwnMargins& m = lined.items[it.kept];
        it.shift = m.shift;
        if (m.setTop == it.top && m.setBottom == it.bottom) {  // else: the margins are new, its own
            it.top = m.top;
            it.bottom = m.bottom;
        }
    }
    const int em = UI::Font::sizeOf(font);
    // CSS middle aligns the margin-box centre with the parent's baseline
    // plus half its x-height. Use the same 0.5em estimate as the ex unit.
    if (UI::cssMiddle(o))
        it.base = (2 * (it.h + it.bottom - it.top) + em + 2) / 4;
    else
        it.base = baselineOf(o, it.bottom, em);
    const int32_t ascent = ascentOf(font), descent = font ? font->base_line : 0;
    it.placed = it.base == ascent && it.h - it.base == descent && !it.top && !it.bottom && !it.shift;
    return it;
}

// Give an item its margins in its line. true: they changed
bool setMargins(LinedRow& lined, const LineItem& it, int32_t top, int32_t bottom) {
    const bool same = top == lv_obj_get_style_margin_top(it.obj, LV_PART_MAIN) &&
                      bottom == lv_obj_get_style_margin_bottom(it.obj, LV_PART_MAIN);
    if (same)
        return false;
    const OwnMargins m{it.obj, it.top, it.bottom, top, bottom, it.shift};
    if (it.kept != kNone) {
        lined.items[it.kept] = m;
    } else {
        lined.items.push_back(m);
    }
    lv_obj_set_style_margin_top(it.obj, top, LV_PART_MAIN);
    lv_obj_set_style_margin_bottom(it.obj, bottom, LV_PART_MAIN);
    return true;
}

// Flex laid a row of words out: each of its lines on its baseline. Flex puts the items of a line
// at its top, each below its margin: a line is the items that start where it starts, above where
// it ends so far (where they would be unmoved); a line of nothing high (a <br>) is no line of text
void lineUpRow(lv_obj_t* row) {
    if (lineLayout.limitReached(row))
        return;
    const lv_font_t* font = lv_obj_get_style_text_font(row, LV_PART_MAIN);
    const auto spacing = UI::cssLineSpacing(row);
    const int32_t ascent = ascentOf(font) + spacing.above;
    const int32_t descent = (font ? font->base_line : 0) + spacing.total - spacing.above;
    LinedRow& lined = lineLayout.state(row);
    P::Array<LineItem> items;
    P::Array<Line> lines;
    const auto room = lv_obj_get_content_width(row);
    const bool bounded = room > 0 && lv_obj_get_style_width(row, 0) != LV_SIZE_CONTENT &&
                         g_core.app().isHtmlDocument();
    int32_t end = LV_COORD_MIN;  // the bottom of the line so far, with its margins
    bool fresh = true;           // the next item starts a line
    for (uint32_t i = 0; i < lv_obj_get_child_count(row); ++i) {
        lv_obj_t* c = lv_obj_get_child(row, static_cast<int32_t>(i));
        const bool out = lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN) || lv_obj_has_flag(c, LV_OBJ_FLAG_IGNORE_LAYOUT) ||
                         lv_obj_has_flag(c, LV_OBJ_FLAG_FLOATING);
        if (out)
            continue;
        // An atomic link is one tap target, but its caption can wrap.
        // LVGL measures a content-width label as one unbroken line even
        // with a percentage max-width. Give oversized links a real width.
        // A shrink-to-fit navigation row needs the opposite dependency:
        // its natural width comes from its labels.
        // Preserve the start of the selected value when an HTML wrapper
        // is narrower than the native control and clips its arrow.
        const bool oversized = bounded && lv_obj_get_width(c) > room;
        const bool select = oversized && lv_obj_check_type(c, &lv_dropdown_class) &&
                            !lv_obj_has_flag(lv_obj_get_parent(row), LV_OBJ_FLAG_OVERFLOW_VISIBLE);
        if (select) {
            lv_obj_set_style_min_width(c, 0, 0);
            lv_obj_set_style_max_width(c, lv_pct(100), 0);
            lv_dropdown_set_symbol(c, nullptr);
        }
        const bool wide = oversized && lv_obj_check_type(c, &lv_label_class);
        const bool link = wide && lv_obj_has_flag(c, LV_OBJ_FLAG_CLICKABLE) &&
                          lv_obj_get_style_width(c, 0) == LV_SIZE_CONTENT;
        const bool caption = link && std::string_view(lv_label_get_text(c)).find(' ') != std::string_view::npos;
        if (caption)
            lv_obj_set_width(c, lv_pct(100));
        lv_area_t a;
        lv_obj_get_coords(c, &a);
        const int32_t moved = movedBy(c);
        const int32_t top = a.y1 - moved - lv_obj_get_style_margin_top(c, LV_PART_MAIN);
        const int32_t bottom = a.y2 + 1 - moved + lv_obj_get_style_margin_bottom(c, LV_PART_MAIN);
        if (top >= end) {  // a line of its own
            fresh = true;
            end = top;
        }
        end = std::max(end, bottom);
        if (lv_obj_get_height(c) <= 0)  // nothing high: a <br> (its margins may be a line's, below 0)
            continue;
        if (fresh)
            lines.push_back(Line{items.size(), items.size(), ascent * kUnits, descent * kUnits, 0});
        fresh = false;
        LineItem it = lineItem(c, lined, font);
        Line& line = lines.back();
        // A word contributes its CSS line box. Inline controls contribute
        // their actual outer height and keep their own baseline.
        const auto extra = lv_obj_check_type(c, &lv_label_class) ? UI::cssLineSpacing(c) : UI::LineSpacing{};
        if (extra.total || spacing.total || extra.above || spacing.above)
            it.placed = false;
        // The background of an inline link extends above and below its
        // text without enlarging the line. An inline-block keeps its box.
        int32_t above = it.top + it.base + extra.above;
        int32_t below = it.h - it.base + it.bottom + extra.total - extra.above;
        const bool inlineLink = lv_obj_check_type(c, &lv_label_class) && UI::cssInlineLink(c);
        if (inlineLink) {
            const int pad = lv_obj_get_style_space_top(c, 0);
            above -= it.top;
            below -= it.bottom + pad + lv_obj_get_style_space_bottom(c, 0);
            it.base += pad;
            it.placed = false;
        }
        line.above = std::max(line.above, above * kUnits - it.shift);
        line.below = std::max(line.below, below * kUnits + it.shift);
        items.push_back(it);
        line.end = items.size();
    }
    bool changed = false;
    int32_t remainder = 0;
    for (size_t k = 0; k < lines.size(); ++k) {  // where a word on the strut holds the baseline
        Line& line = lines[k];
        // Round the baseline and bottom to pixels, carrying the fraction to
        // the next line so a repeated index cannot move a whole paragraph.
        const int32_t baseline = remainder + line.above;
        const int32_t bottom = baseline + line.below;
        line.above = roundedOffset(baseline);
        const int32_t pixels = roundedOffset(bottom);
        line.below = pixels - line.above;
        remainder = bottom - pixels * kUnits;
        for (size_t i = line.first; i < line.end; ++i) {
            if (items[i].placed)
                line.rise = line.above - ascent;
        }
    }
    for (size_t k = 0; k < lines.size(); ++k) {
        const Line& line = lines[k];
        const int32_t next = k + 1 < lines.size() ? lines[k + 1].rise : 0;
        const int extra = line.end == lined.clearAfter ? lined.clearance : 0;
        const int32_t track = line.above + line.below - line.rise + next + extra;
        // What makes the track as high: the items off the strut, each as high as it with its margins;
        // in a line of words on the strut alone lower than the track (the next line rises into it),
        // the last word's margin below
        bool held = false;
        for (size_t i = line.first; i < line.end; ++i)
            held = held || !items[i].placed;
        const bool low = !held && track > ascent + descent;
        for (size_t i = line.first; i < line.end; ++i) {
            const LineItem& it = items[i];
            int32_t top = 0, bottom = low && i + 1 == line.end ? track - it.h : 0;
            if (!it.placed) {
                top = line.above - line.rise + roundedOffset(it.shift) - it.base;
                bottom = track - top - it.h;
            }
            changed = setMargins(lined, it, top, bottom) || changed;
        }
    }
    // the first line's rise: the row makes room on top
    const int32_t pad = lv_obj_get_style_pad_top(row, LV_PART_MAIN);
    const int32_t ownPad = lined.padded && lined.setPadTop == pad ? lined.padTop : pad;
    const int32_t padTop = ownPad + (lines.empty() ? 0 : lines.front().rise);
    if (padTop != pad) {
        lined.padTop = ownPad;
        lined.setPadTop = padTop;
        lined.padded = true;
        lv_obj_set_style_pad_top(row, padTop, LV_PART_MAIN);
        changed = true;
    }
    lineLayout.finish(row, lined, changed);
}
#endif

// What happens to a row of words: text-align of the row or above it changed (CSS applied later, a
// script's el.style); flex laid it out; it goes. One handler for all, the row's only event: one
// costs a row as much memory as a handful of words
void onWordsRow(lv_event_t* e) {
    lv_obj_t* row = static_cast<lv_obj_t*>(lv_event_get_current_target(e));
    if (lv_event_get_target(e) != row)  // a child's, bubbled up
        return;
    switch (lv_event_get_code(e)) {
        case LV_EVENT_STYLE_CHANGED: placeWords(row, lv_event_get_user_data(e) != nullptr); break;
#if !defined(LVGL_MOCK_ENABLED)
        case LV_EVENT_LAYOUT_CHANGED: lineUpRow(row); break;
        case LV_EVENT_DELETE: lineLayout.remove(row); break;
#endif
        default: break;
    }
}

// An RTL line keeps its (left-to-right) words in their order and starts at the right; any line
// follows text-align, now and when it changes
void alignWordsRow(lv_obj_t* row) {
    const bool rtl = lv_obj_get_style_base_dir(row, LV_PART_MAIN) == LV_BASE_DIR_RTL;
    if (rtl)
        lv_obj_set_style_base_dir(row, LV_BASE_DIR_LTR, LV_PART_MAIN);
    placeWords(row, rtl);
    lv_obj_add_event_cb(row, onWordsRow, LV_EVENT_ALL, rtl ? row : nullptr);
}

// Reserve the whole word on its first fragment. Subsequent fragments still
// draw and receive taps separately, but cannot wrap away from the first.
void joinFragments(lv_obj_t* row, int count, int gap) {
#ifndef LVGL_MOCK_ENABLED
    int remaining = 0;
    for (int i = 1; i < count; ++i) {
        auto* part = lv_obj_get_child(row, -i);
        const char* text = lv_label_get_text(part);
        const auto* font = lv_obj_get_style_text_font(part, 0);
        const int spacing = lv_obj_get_style_text_letter_space(part, 0);
        const int margin = lv_obj_get_style_margin_right(part, 0);
        const int advance = lv_text_get_width(text, std::strlen(text), font, spacing) + margin;
        // Stop at an oversized fragment but keep the already joined suffix
        // balanced, so the following text never overlaps it.
        if (advance > 32767 - gap - remaining) {
            count = i;
            break;
        }
        if (remaining)
            lv_obj_set_style_margin_right(part, margin + remaining, 0);
        remaining += advance;
        lv_obj_set_style_margin_left(part, -remaining - gap, 0);
    }
    auto* first = lv_obj_get_child(row, -count);
    lv_obj_set_style_margin_right(first, lv_obj_get_style_margin_right(first, 0) + remaining, 0);
#else
    (void)row;
    (void)count;
    (void)gap;
#endif
}

// Text with widgets, several links or sup/sub: a row that wraps word by word, like an HTML line box
void Seg::asWords() {
    lv_obj_t* row = plainObj(box_);
    // Anonymous controls in a horizontal flex container share the line
    // with headings and other items. Their intrinsic width is not 100%.
    const bool controls = !owner_ && g_core.app().isHtmlDocument() &&
                          lv_obj_get_style_flex_flow(box_, 0) == LV_FLEX_FLOW_ROW &&
                          std::all_of(items_.begin(), items_.end(), [](const Item& i) {
                              if (i.type != Item::ATOM)
                                  return i.text.find_first_not_of(' ') == P::String::npos;
                              return !is(i.atom.name, "a") || isImageOnly(i.atom, "img");
                          });
    lv_obj_set_width(row, controls ? LV_SIZE_CONTENT : lv_pct(100));
    const bool anonymous = !owner_ && g_core.app().isHtmlDocument();
    const auto flow = lv_obj_get_style_flex_flow(box_, 0);
    const bool flexLine = anonymous && flow == LV_FLEX_FLOW_ROW;
    const bool wrapFlex = anonymous && flow == LV_FLEX_FLOW_ROW_WRAP && UI::cssFlexContainer(box_);
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, flexLine ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_ROW_WRAP);
    // each item at the top of its line, and the lines touch, as a browser's; then lineUpRow puts
    // each line on its baseline
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    UI::letOverflow(row);  // a line box clips nothing either; before the element's CSS (overflow: hidden)
    decorate(row);
    if (wrapFlex) {
        // The anonymous row contains the actual flex items. Keep the
        // parent's distribution and alignment instead of a text baseline.
        lv_obj_set_flex_align(row, lv_obj_get_style_flex_main_place(box_, 0),
                              lv_obj_get_style_flex_cross_place(box_, 0),
                              lv_obj_get_style_flex_track_place(box_, 0));
    } else if (flexLine) {
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    } else {
        // A lone inline image needs no space for text descenders in
        // quirks mode. Mixed lines still use their shared baseline.
        const bool alone = items_.size() == 1 && items_[0].type == Item::ATOM;
        const auto& tag = items_[0].atom;
        const bool image = alone && (is(tag.name, "img") || (is(tag.name, "a") && isImageOnly(tag, "img")));
        if (!image || !quirksMode(box_))
            alignWordsRow(row);
    }
    // A collapsed space is a gap *between* words. Flex drops its column gap
    // at a line break, but counts a space inside a label against the line width.
    // Keep literal whitespace, live bindings and mixed widget rows on their own path.
    const bool wordGaps = !ctx_.pre && !flexLine && g_core.app().isHtmlDocument() &&
                          !lv_obj_get_style_pad_column(row, 0) &&
                          std::none_of(items_.begin(), items_.end(), [](const Item& i) {
                              return i.type == Item::ATOM;
                          });
    const auto* rowFont = lv_obj_get_style_text_font(row, LV_PART_MAIN);
    const int gapWidth = wordGaps ? lv_font_get_glyph_width(rowFont, ' ', 0) : 0;
    if (gapWidth)
        lv_obj_set_style_pad_column(row, gapWidth, 0);
    int wordRemainder = 0;
    int fragments = 0;
    lv_obj_t* atom = nullptr;  // the widget made last, while only spaces came after it
    int32_t space = 0;         // those spaces: the gap to the next widget
    for (size_t k = 0; k < items_.size(); ++k) {
        const Item& it = items_[k];
        if (it.type == Item::ATOM) {
            const uint32_t before = lv_obj_get_child_count(row);
            const auto* meta = info(it.atom.name);
            if (meta && meta->kind == Kind::Inline)
                linkAtom(it.atom, it.st, row, ctx_);
            else
                renderAtom(it.atom, row);
            if (lv_obj_get_child_count(row) == before + 1) {  // one made of nothing (type="hidden"):
                lv_obj_t* made = lv_obj_get_child(row, -1);   // the spaces around it are one
                const bool share = flexLine && lv_obj_get_style_width(made, 0) == lv_pct(100);
                if (share)
                    lv_obj_set_flex_grow(made, 1);
                // A growing field needs a definite row width to share with
                // its submit button. A content-sized row would collapse it.
                const bool field = controls && lv_obj_get_style_flex_grow(made, 0) > 0;
                if (field)
                    lv_obj_set_flex_grow(row, 1);
                gapBetween(atom, made, space);
                atom = made;
                space = 0;
            }
            continue;
        }
        // Only spaces between two widgets: a gap a browser drops where the line breaks between
        // them. As a margin of one of the two it is a gap on one line and nothing at a break, where
        // a word of its own would be a line of its own
        const bool gap = atom && k + 1 < items_.size() && items_[k + 1].type == Item::ATOM &&
                         it.type == Item::TEXT && it.text.find_first_not_of(' ') == P::String::npos;
        if (gap) {
            const lv_font_t* font = runFont(it.st, lv_obj_get_style_text_font(row, LV_PART_MAIN));
            if (!font)
                font = lv_obj_get_style_text_font(row, LV_PART_MAIN);
            space = lv_font_get_glyph_width(font, ' ', 0);
            continue;
        }
        atom = nullptr;
        space = 0;
        if (it.type == Item::BREAK) {
            wordRemainder = 0;
            fragments = 0;
            lv_obj_t* br = plainObj(row);
            lv_obj_set_size(br, lv_pct(100), 0);
            continue;
        }
        const P::String& text = it.text;
        for (size_t i = 0; i < text.size();) {
            const size_t endw = wordEnd(text, i);
            const bool spaced = gapWidth && text[endw - 1] == ' ';
            const P::String word = text.substr(i, endw - i - (spaced ? 1 : 0));
            i = endw;
            if (word.empty())
                continue;
            const bool live = !g_core.app().isHtmlDocument() && word.find('{') != P::String::npos;
            lv_obj_t* w = lv_label_create(row);  // a lone " " too: the gap between two links
            lv_label_set_text(w, live ? render_template(word.c_str()).c_str() : word.c_str());
            // Adjacent runs can change style in the middle of a word.
            const bool joined = gapWidth && !spaced && k + 1 < items_.size() &&
                                items_[k + 1].type == Item::TEXT && !items_[k + 1].text.empty() &&
                                items_[k + 1].text.front() != ' ';
            if (it.st.color != kInherit) lv_obj_set_style_text_color(w, lv_color_hex(it.st.color), LV_PART_MAIN);
            if (it.st.opa < LV_OPA_COVER) lv_obj_set_style_text_opa(w, it.st.opa, LV_PART_MAIN);
            const lv_font_t* around = lv_obj_get_style_text_font(w, LV_PART_MAIN);  // the row's
            const auto* selected = runFont(it.st, around);
            if (selected)
                lv_obj_set_style_text_font(w, selected, LV_PART_MAIN);
            if (gapWidth) {
                const auto* font = selected ? selected : around;
                const int adjustment = UI::Font::wordAdjustment(font, word.c_str(), wordRemainder, spaced ? gapWidth : 0);
                if (adjustment)
                    lv_obj_set_style_margin_right(w, adjustment, 0);
                ++fragments;
                if (!joined) {
                    if (fragments > 1)
                        joinFragments(row, fragments, gapWidth);
                    fragments = 0;
                }
            }
#if !defined(LVGL_MOCK_ENABLED)
            if (it.st.decor) {
                lv_obj_set_style_text_decor(w, static_cast<lv_text_decor_t>(
                    ((it.st.decor & kUnderline) ? LV_TEXT_DECOR_UNDERLINE : 0) |
                    ((it.st.decor & kStrike) ? LV_TEXT_DECOR_STRIKETHROUGH : 0)), LV_PART_MAIN);
            }
            // Keep an index's baseline separate from CSS transforms.
            if (it.st.shift)
                lineLayout.state(row).items.push_back({w, 0, 0, 0, 0, it.st.shift});
#else
            // The mock has no layout pass. Expose the resulting displacement.
            if (it.st.shift)
                lv_obj_set_style_translate_y(w, roundedOffset(it.st.shift), LV_PART_MAIN);
#endif
            if (it.st.middle)
                UI::markMiddle(w);
            if (it.st.lineHeight != kInheritLineHeight)
                UI::setLineHeightRule(w, it.st.lineHeight);
            makeClickable(w, it.st.href, it.st.onclick);
            if (live) {  // {var}: the TelaOS binding mechanism keeps the word up to date
                TagRef none;
                none.name = "#text";
                none.astart = none.aend = "";
                applyGlobal(none, w, word.c_str());
            }
        }
    }
}

// ============ Walking content ============

[[gnu::noinline]] bool hasBlockOrAtom(const char* p, const char* end) {
    while (p < end) {
        p = static_cast<const char*>(memchr(p, '<', end - p));
        if (!p) return false;
        TagRef t;
        if (p + 1 < end && isalpha(static_cast<unsigned char>(p[1])) && readTag(p, end, t)) {
            p = t.next;
            if (is(t.name, "br") || is(t.name, "wbr")) continue;  // line breaks stay inline
            const TagInfo* ti = info(t.name);
            if (isAtomName(t.name) || (!ti && isTelaTag(t.name))) return true;
            if (ti && ti->kind != Kind::Inline && ti->kind != Kind::Hidden) return true;
            if (ti && ti->kind == Kind::Inline && hasBlockOrAtom(t.cstart, t.cend)) return true;
        } else {
            ++p;
        }
    }
    return false;
}

// Text with its characters in reverse order (UTF-8 aware). A {var} stays whole and live: its
// value is not known here.
P::String reversedText(const P::String& text) {
    P::String out;
    out.reserve(text.size());
    for (size_t end = text.size(); end > 0;) {
        size_t start = end - 1;
        const size_t open = text[start] == '}' ? text.rfind('{', start) : P::String::npos;
        if (open != P::String::npos && text.find(' ', open) > start) {
            start = open;
        } else {
            while (start > 0 && (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80) --start;  // to the lead byte
        }
        out.append(text, start, end - start);
        end = start;
    }
    return out;
}

// <bdo dir="rtl">: its characters go right to left (a bidi override does just that)
[[gnu::noinline]] void bdoRtl(const TagRef& t, Seg& seg, const Style& st) {
    Seg inner(nullptr, seg.ctx());
    inner.continueAfter(seg);
    walk(t.cstart, t.cend, inner, st, true);
    const auto& items = inner.items();
    for (size_t i = items.size(); i-- > 0;) {
        const auto& it = items[i];
        if (it.type == Seg::Item::TEXT) seg.shown(reversedText(it.text), it.st);
        else if (it.type == Seg::Item::BREAK) seg.lineBreak();
        else seg.atom(it.atom);
    }
}

// <span class="material-symbols-outlined">home</span>, <i class="material-icons">home</i>: in a
// browser the icon font turns the name into the icon; here the name is looked up. An unknown name
// stays text, as it does without the font. False: not an icon, t renders as usual.
[[gnu::noinline]] bool iconTag(const TagRef& t, Seg& seg, const Style& st) {
    if (!t.cstart || t.cend <= t.cstart) return false;
    std::string_view classes;
    if (!UI::Css::findAttr(rawAttrs(t), "class", classes) || !isIconClass(classes)) return false;
    std::string_view name(t.cstart, static_cast<size_t>(t.cend - t.cstart));
    const size_t first = name.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return false;
    name = name.substr(first, name.find_last_not_of(" \t\r\n") + 1 - first);
    if (name.find_first_of("<&") != std::string_view::npos) return false;  // markup or an entity: text
    P::String rendered;  // {var}: the name it holds now (a live paragraph rebuilds on change)
    if (name.find('{') != std::string_view::npos) {
        rendered = render_template(P::String(name).c_str());
        name = rendered;
    }
    const uint32_t code = UI::Font::iconCode(name);
    if (!code) return false;
    P::String glyph;
    appendUtf8(glyph, code);
    InlineLayout layout;
    const auto style = derive(st, t, L_PLAIN, seg.look().font, kIconPx, layout);
    if (!layout.hidden)
        seg.shown(glyph, style);
    return true;
}

void shrinkLine(lv_obj_t* box);

// A block-level inline tag (or a link around widgets) splits the surrounding
// text. Its children inherit line-height from the newly created box.
[[gnu::noinline]] void inlineBox(const TagRef& t, Seg& seg, Style& s) {
    seg.flush();
    lv_obj_t* b = newBox(seg.box());
    makeClickable(b, s.href, s.onclick);
    applyGlobal(t, b);
    s.lineHeight = kInheritLineHeight;
    Inside in(t);
    Seg inner(b, seg.ctx());
    walk(t.cstart, t.cend, inner, s, false);
    inner.flush();
    const auto flow = lv_obj_get_style_flex_flow(b, 0);
    if (flow == LV_FLEX_FLOW_ROW && lv_obj_get_child_count(b) > 1)
        shrinkLine(b);
    collapse(b);
    noteObj(seg.box(), b, 0, 0);
}

bool isImageOnly(const TagRef& t, const char* name) {
    const char* p = t.cstart;
    while (p < t.cend && isspace(static_cast<unsigned char>(*p)))
        ++p;
    TagRef img;
    const bool match = p < t.cend && *p == '<' && readTag(p, t.cend, img) && is(img.name, name);
    if (!match)
        return false;
    p = img.next;
    while (p < t.cend && isspace(static_cast<unsigned char>(*p)))
        ++p;
    return p == t.cend;
}

void inlineTag(const TagRef& t, const TagInfo* ti, Seg& seg, const Style& st, bool inlineOnly = false) {
    const uint8_t look = ti ? ti->look : L_PLAIN;
    if (look == L_SKIP) return;
    if (iconTag(t, seg, st)) return;
    InlineLayout layout;
    Style s = derive(st, t, look, seg.runSize(), 0, layout);
    if (layout.hidden)
        return;
    // Preserve the link as a single clickable box, including its padding.
    // An image link participates in the surrounding line just like an image.
    const bool web = seg.box() && g_core.app().isHtmlDocument();
    const bool picture = web && look == L_LINK && (isImageOnly(t, "img") || isImageOnly(t, "picture"));
    // A plain link can have spacing without a background or border.
    // Keep multi-word runs splittable until we support fragmented boxes.
    const bool spacedWord = look == L_LINK && layout.spaced && !layout.block && t.cstart && t.cend > t.cstart &&
                            std::string_view(t.cstart, t.cend - t.cstart).find_first_of(" <\t\r\n") == std::string_view::npos;
    const bool control = look == L_LINK && (layout.inlineBox || layout.decorated || picture || spacedWord);
    const bool atomic = web && (inlineOnly || !layout.positioned) && (control || layout.positioned);
    const bool simple = atomic && (picture || !hasBlockOrAtom(t.cstart, t.cend));
    if (simple && layout.floated && !inlineOnly) {
        seg.flush();
        linkAtom(t, s, seg.box(), seg.ctx());
        auto* box = lv_obj_get_child(seg.box(), -1);
        lv_obj_add_flag(box, LV_OBJ_FLAG_IGNORE_LAYOUT);
        lv_obj_align(box, LV_ALIGN_TOP_RIGHT, 0, 0);
        return;
    }
    if (simple) {
        seg.atom(t);
        seg.items().back().st = s;
        return;
    }
    const bool canSplit = !inlineOnly && seg.box();
    const bool box = canSplit && (layout.block || layout.positioned || hasBlockOrAtom(t.cstart, t.cend));
    if (box) {
        inlineBox(t, seg, s);
        return;
    }
    Inside in(t);
    if (is(t.name, "bdo") && lower(attr(t, "dir")) == "rtl") {
        bdoRtl(t, seg, s);
        return;
    }
    if (look == L_QUOTE) seg.text("\xE2\x80\x9C", "\xE2\x80\x9C" + 3, s);  // “
    if (look == L_RT) seg.text("(", "(" + 1, s);
    walk(t.cstart, t.cend, seg, s, true);
    if (look == L_RT) seg.text(")", ")" + 1, s);
    if (look == L_QUOTE) seg.text("\xE2\x80\x9D", "\xE2\x80\x9D" + 3, s);  // ”
}

[[gnu::noinline]] void parseStyleTag(const TagRef& t) {
    UI::Css::instance().parse(std::string_view(t.cstart, t.cend - t.cstart));
    LOG_D(Log::UI, "html: <style> in body parsed");
}

// rel="stylesheet": one of the words of rel. "alternate stylesheet" is off until chosen, as in a
// browser
bool stylesheetTokens(std::string_view rel) {
    bool sheet = false;
    bool alternate = false;
    size_t i = 0;
    while (i < rel.size()) {
        while (i < rel.size() && isspace(static_cast<unsigned char>(rel[i])))
            ++i;
        const size_t from = i;
        while (i < rel.size() && !isspace(static_cast<unsigned char>(rel[i])))
            ++i;
        const std::string_view word = rel.substr(from, i - from);
        if (sameNoCase(word, "stylesheet"))
            sheet = true;
        else if (sameNoCase(word, "alternate"))
            alternate = true;
    }
    return sheet && !alternate;
}

// <link> on a page: its stylesheet counts from here on, as a <style> here would. It draws nothing
[[gnu::noinline]] void linkTag(const TagRef& t) {
    linkStylesheet(attr(t, "rel"), attr(t, "href"), attr(t, "media"), has(t, "disabled"));
}

// A paragraph styled as inline participates in its parent's line. Keep
// addressable widgets and flex items as separate objects.
[[gnu::noinline]] bool inlineParagraph(const TagRef& t, lv_obj_t* parent) {
    if (!parent || !g_core.app().isHtmlDocument() || has(t, "id"))
        return false;
    if (UI::cssFlexContainer(parent))
        return false;
    bool run = false;
    for (const auto& d : textDecls(t)) {
        if (d.name == "display")
            run = sameNoCase(d.value, "inline");
        if (d.name == "float" && !sameNoCase(d.value, "none"))
            return false;
        if (d.name == "position" && !sameNoCase(d.value, "static"))
            return false;
    }
    return run && !hasBlockOrAtom(t.cstart, t.cend);
}

void handleTag(const TagRef& t, Seg& seg, const Style& st, bool inlineOnly) {
    const char* n = t.name.c_str();
    if (is(n, "br")) {
        seg.lineBreak();
        return;
    }
    if (is(n, "wbr")) return;
    if (is(n, "link")) {
        linkTag(t);
        return;
    }
    const TagInfo* ti = info(n);
    if (ti && ti->kind == Kind::Hidden) return;
    if (is(n, "style")) {
        parseStyleTag(t);
        return;
    }
    if (isAtomName(n)) {
        seg.atom(t);
        return;
    }
    if (is(n, "p") && inlineParagraph(t, seg.box())) {
        inlineTag(t, nullptr, seg, st, inlineOnly);
        return;
    }
    if (ti && ti->kind == Kind::Inline) {
        inlineTag(t, ti, seg, st, inlineOnly);
        return;
    }
    if (!ti && !isTelaTag(n)) {  // unknown element: its content shows, as in a browser
        Inside in(t);
        walk(t.cstart, t.cend, seg, st, inlineOnly);
        return;
    }
    if (inlineOnly) {  // a block inside inline content: keep its text in the line
        Inside in(t);
        walk(t.cstart, t.cend, seg, st, true);
        return;
    }
    seg.flush();
    const uint32_t from = lv_obj_get_child_count(seg.box());
    renderBlock(t, seg.box(), seg.ctx());
    noteBlock(t, seg.box(), from, seg.ctx());
}

void walk(const char* p, const char* end, Seg& seg, const Style& st, bool inlineOnly) {
    while (p < end) {
        if (*p != '<') {
            const char* s = p;
            const auto* next = static_cast<const char*>(memchr(p, '<', end - p));
            p = next ? next : end;
            seg.text(s, p, st);
            continue;
        }
        if (commentAt(p, end)) {
            p = skipMarkup(p, end);
            continue;
        }
        if (p + 1 < end && (p[1] == '/' || p[1] == '!' || p[1] == '?')) {  // stray end tag, doctype
            p = skipMarkup(p, end);
            continue;
        }
        TagRef t;
        if (!readTag(p, end, t, seg.ctx().mode)) {  // a lone '<' is text
            seg.text(p, p + 1, st);
            ++p;
            continue;
        }
        p = t.next;
        handleTag(t, seg, st, inlineOnly);
    }
}

#ifndef LVGL_MOCK_ENABLED
// A group of left floats with definite widths can use the native wrapping
// row. Preserve normal block layout when text or other blocks intervene.
bool floatColumns(lv_obj_t* box) {
    unsigned count = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_count(box); ++i) {
        auto* child = lv_obj_get_child(box, i);
        if (lv_obj_has_flag(child, LV_OBJ_FLAG_HIDDEN))
            continue;
        const bool left = UI::cssFloated(child) && !lv_obj_has_flag(child, kFloatRight);
        if (!left || !stacks(child) || UI::cssAutoFloat(child))
            return false;
        ++count;
    }
    return count > 1;
}

// A replaced inline image and a following inline-block share a line,
// even if the second item contains multiple block-level text runs.
bool pictureAndCaption(lv_obj_t* box) {
    if (lv_obj_get_child_count(box) != 2)
        return false;
    auto* row = lv_obj_get_child(box, 0);
    auto* caption = lv_obj_get_child(box, 1);
    const bool pair = UI::cssInlineBlock(caption) && !stacks(row) && lv_obj_get_child_count(row) == 1;
    if (!pair)
        return false;
    auto* image = lv_obj_get_child(row, 0);
    const bool inlineImage = lv_obj_check_type(image, &lv_image_class) &&
                             !lv_obj_has_flag(image, LV_OBJ_FLAG_IGNORE_LAYOUT);
    if (!inlineImage)
        return false;
    lv_obj_set_width(row, LV_SIZE_CONTENT);
    lv_obj_set_width(caption, LV_SIZE_CONTENT);
    shrinkLine(caption);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW_WRAP);
    const auto align = lv_obj_get_style_text_align(box, 0);
    const auto place = align == LV_TEXT_ALIGN_CENTER ? LV_FLEX_ALIGN_CENTER : LV_FLEX_ALIGN_START;
    lv_obj_set_flex_align(box, place, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return true;
}

// A full-width inline-block with a negative end margin leaves room for a
// trailing right float. LVGL otherwise widens the field by the negative
// margin and places the float on the next line. Let the actual button width
// (including a text fallback for a missing sprite) determine the space left.
void trailingFloat(lv_obj_t* box) {
    auto* field = lv_obj_get_child(box, -2);
    auto* line = lv_obj_get_child(box, -1);
    const bool full = UI::cssInlineBlock(field) && lv_obj_get_style_width(field, 0) == lv_pct(100);
    if (!full || lv_obj_get_child_count(line) != 1)
        return;
    auto* control = lv_obj_get_child(line, 0);
    const int margin = lv_obj_get_style_margin_right(field, 0);
    if (margin >= 0 || !lv_obj_has_flag(control, kFloatRight))
        return;
    const auto offset = lv_obj_get_style_translate_x(control, 0);
    if (offset < 0 || offset > -margin)
        return;
    // Hidden form controls can leave an empty anonymous row.
    const auto count = lv_obj_get_child_count(box);
    for (uint32_t i = 0; i < count - 2; ++i) {
        auto* row = lv_obj_get_child(box, i);
        const bool empty = lv_obj_check_type(row, &lv_obj_class) && !lv_obj_get_child_count(row) &&
                           lv_obj_get_style_layout(row, 0) == LV_LAYOUT_FLEX && !stacks(row);
        if (!empty)
            return;
    }
    for (uint32_t i = 0; i < count - 2; ++i)
        lv_obj_set_width(lv_obj_get_child(box, i), 0);
    lv_obj_set_style_margin_right(field, 0, 0);
    lv_obj_set_flex_grow(field, 1);
    lv_obj_set_width(line, LV_SIZE_CONTENT);
    lv_obj_set_style_margin_right(line, -offset, 0);
    lv_obj_set_style_translate_x(control, 0, 0);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
}

void arrangeFloats(lv_obj_t* box) {
    if (!stacks(box) || !g_core.app().isHtmlDocument())
        return;
    const auto count = lv_obj_get_child_count(box);
    if (count < 2 || UI::cssFlexContainer(box))
        return;
    if (!floatColumns(box)) {
        if (!pictureAndCaption(box))
            trailingFloat(box);
        return;
    }
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
}
#endif

void renderInto(const TagRef& t, lv_obj_t* box, const LayoutContext& ctx) {
    Inside in(t);
    Seg seg(box, ctx);
    walk(t.cstart, t.cend, seg, plainStyle(), false);
    seg.flush();
#ifndef LVGL_MOCK_ENABLED
    arrangeFloats(box);
#endif
    collapse(box);  // its children are all there: their margins
}

// ============ Elements ============

void delegate(const TagRef& t, lv_obj_t* box) {  // a TelaOS tag inside HTML content
    if (!t.src) return;
    parse_children(t.src, static_cast<int>(t.next - t.src), box);
}

void textBlock(const TagRef& t, lv_obj_t* box, const LayoutContext& ctx);

[[gnu::noinline]] void textElement(const TagRef& t, lv_obj_t* box, const LayoutContext& ctx) {
    auto* group = ctx.fieldset;
    const bool legend = group && group->box == box && !group->legend && is(t.name, "legend");
    const auto before = lv_obj_get_child_count(box);
    textBlock(t, box, ctx);
    if (legend && lv_obj_get_child_count(box) == before + 1)
        group->legend = lv_obj_get_child(box, -1);
}

// The paragraph object is only created on flush. Relative sizes and baseline
// shifts in its children need the paragraph's font before that.
[[gnu::noinline]] int textFont(const TagRef& t, int parent, int fallback) {
    for (const auto& d : textDecls(t)) {
        if (d.name != "font-size")
            continue;
        const int px = UI::cssFontSize(d.value, parent);
        if (px > 0)
            return px;
    }
    return fallback;
}

[[gnu::noinline]] void textBlock(const TagRef& t, lv_obj_t* box, const LayoutContext& ctx) {
    const int parent = UI::Font::sizeOf(lv_obj_get_style_text_font(box, LV_PART_MAIN));
    const TextLook look = lookFor(t.name, parent);
    // A heading with inline-block layout can contain a block subtitle.
    // The usual single paragraph representation cannot split those runs.
    bool separate = false;
    const bool heading = look.font && g_core.app().isHtmlDocument();
    if (heading) {
        for (const auto& decl : textDecls(t)) {
            if (decl.name == "display")
                separate = sameNoCase(decl.value, "inline-block");
        }
    }
    if (!separate && !hasBlockOrAtom(t.cstart, t.cend)) {
        const bool rich = memchr(t.cstart, '<', t.cend - t.cstart) != nullptr;
        const int font = rich ? textFont(t, parent, look.font) : look.font;
        Inside in(t);  // its runs and widgets are inside it; its own style ignores this (see CssScope)
        Seg seg(box, ctx, &t, look, font);
        walk(t.cstart, t.cend, seg, plainStyle(), true);
        // A hidden child can leave an empty heading with its own height and
        // background. Addressable text still needs a label for ui.setText.
        const bool named = seg.empty() && !attr(t, "id").empty();
        const bool paragraph = g_core.app().isHtmlDocument() && is(t.name, "p");
        if (seg.empty() && (named || rich || paragraph)) {
            lv_obj_t* l = named ? newTextLabel(box, "") : newBox(box);
            applyLook(l, look);
            applyGlobal(t, l);
            return;
        }
        seg.flush();
        return;
    }
    lv_obj_t* b = newBox(box);
    applyLook(b, look);
    applyGlobal(t, b);
    renderInto(t, b, ctx);
}


#if !defined(LVGL_MOCK_ENABLED)
// A fieldset's border with its legend on it, as a browser draws it: the top line through the
// middle of the legend, stopped either side of it. The border is the fieldset's own, as CSS and the
// theme give it, drawn three times clipped: left of the legend, right of it and below it
void drawFieldsetBorder(lv_event_t* e) {
    auto* fs = static_cast<lv_obj_t*>(lv_event_get_current_target(e));
    lv_draw_rect_dsc_t frame;
    lv_draw_rect_dsc_init(&frame);
    lv_obj_init_draw_rect_dsc(fs, LV_PART_MAIN, &frame);
    if (frame.border_width <= 0 || frame.border_opa <= LV_OPA_MIN)
        return;
    frame.bg_opa = LV_OPA_TRANSP;  // the rest of the fieldset lv_obj has drawn
    frame.bg_image_src = nullptr;
    frame.shadow_width = 0;
    frame.outline_width = 0;
    frame.border_side = LV_BORDER_SIDE_FULL;
    lv_area_t area;
    lv_obj_get_coords(fs, &area);
    lv_layer_t* layer = lv_event_get_layer(e);
    auto* legend = static_cast<lv_obj_t*>(lv_event_get_user_data(e));
    bool shown = false;  // the legend may have gone (ui.remove) or be hidden: then the whole border
    for (uint32_t i = 0; i < lv_obj_get_child_count(fs) && !shown; ++i) {
        shown = lv_obj_get_child(fs, static_cast<int32_t>(i)) == legend && !lv_obj_has_flag(legend, LV_OBJ_FLAG_HIDDEN);
    }
    if (!shown) {
        lv_draw_rect(layer, &frame, &area);
        return;
    }
    lv_area_t lg;
    lv_obj_get_coords(legend, &lg);
    area.y1 = (lg.y1 + lg.y2 + 1) / 2 - frame.border_width / 2;
    const lv_area_t clip = layer->_clip_area;  // as LVGL's widgets clip a part of what they draw
    const lv_area_t parts[] = {{LV_COORD_MIN, LV_COORD_MIN, lg.x1 - 1, LV_COORD_MAX},
                               {lg.x2 + 1, LV_COORD_MIN, LV_COORD_MAX, LV_COORD_MAX},
                               {lg.x1, lg.y2 + 1, lg.x2, LV_COORD_MAX}};
    for (const lv_area_t& part : parts) {
        const lv_area_t c = {LV_MAX(clip.x1, part.x1), LV_MAX(clip.y1, part.y1), LV_MIN(clip.x2, part.x2),
                             LV_MIN(clip.y2, part.y2)};
        if (c.x1 > c.x2 || c.y1 > c.y2)
            continue;
        layer->_clip_area = c;
        lv_draw_rect(layer, &frame, &area);
    }
    layer->_clip_area = clip;
}
#endif

// A fieldset's rendered legend, as a browser lays it out: on the top border, as wide as its text
// with 2px aside (no wider than the fieldset), the fieldset's padding above under it. LVGL draws
// none of the border, drawFieldsetBorder all of it: its width goes into the padding of the three
// sides below the legend, so what is inside stays where the border left it
void legendOnBorder(lv_obj_t* fs, lv_obj_t* legend) {
    lv_obj_set_width(legend, LV_SIZE_CONTENT);
    lv_obj_set_style_max_width(legend, lv_pct(100), LV_PART_MAIN);
    lv_obj_set_style_pad_left(legend, 2, LV_PART_MAIN);
    lv_obj_set_style_pad_right(legend, 2, LV_PART_MAIN);
    const int32_t padTop = lv_obj_get_style_pad_top(fs, LV_PART_MAIN);
    const int32_t bw = lv_obj_get_style_border_width(fs, LV_PART_MAIN);
    lv_obj_set_style_pad_top(fs, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_left(fs, lv_obj_get_style_pad_left(fs, LV_PART_MAIN) + bw, LV_PART_MAIN);
    lv_obj_set_style_pad_right(fs, lv_obj_get_style_pad_right(fs, LV_PART_MAIN) + bw, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(fs, lv_obj_get_style_pad_bottom(fs, LV_PART_MAIN) + bw, LV_PART_MAIN);
    lv_obj_set_style_border_side(fs, LV_BORDER_SIDE_NONE, LV_PART_MAIN);
    // The padding under the legend is not a margin that joins the next one's: the legend keeps it
    // as its own, and what comes after keeps its margin above (collapse writes them)
    Margin& m = boxes.margins(fs).kids[legend];
    m.keep = true;
    m.own[kAbove] = 0;
    m.own[kBelow] = static_cast<int16_t>(padTop);
    collapse(fs);
#if !defined(LVGL_MOCK_ENABLED)
    lv_obj_add_event_cb(fs, drawFieldsetBorder, LV_EVENT_DRAW_MAIN, legend);
#endif
}

// Only fieldsets need a nested context and storage for the first legend.
[[gnu::noinline]] void renderFieldset(const TagRef& t, lv_obj_t* b, const LayoutContext& ctx) {
    Fieldset group{b};
    LayoutContext inner = ctx;
    inner.fieldset = &group;
    renderInto(t, b, inner);
    if (group.legend)
        legendOnBorder(b, group.legend);
    if (has(t, "disabled"))  // every control inside is off
        forms.disableChildren(b);
}

[[gnu::noinline]] void blockElement(const TagRef& t, lv_obj_t* box, const LayoutContext& ctx) {
    const char* n = t.name.c_str();
    if (is(n, "body")) {  // the flow root already is the body
        applyDir(box, attr(t, "dir").c_str());
        renderInto(t, box, ctx);
        return;
    }
    lv_obj_t* b = newBox(box);
    // a browser's margins aside: LVGL takes them off the block's 100% width, as CSS does
    if (is(n, "blockquote") || is(n, "figure")) {
        lv_obj_set_style_margin_left(b, kBlockIndent, LV_PART_MAIN);
        lv_obj_set_style_margin_right(b, kBlockIndent, LV_PART_MAIN);
        const bool dim = is(n, "blockquote") && !g_core.app().isHtmlDocument();
        if (dim)
            lv_obj_set_style_text_color(b, lv_color_hex(kH2), LV_PART_MAIN);
    } else if (is(n, "dd")) {  // on the side its lines start
        if (rtlIn(t, box)) lv_obj_set_style_margin_right(b, kBlockIndent, LV_PART_MAIN);
        else lv_obj_set_style_margin_left(b, kBlockIndent, LV_PART_MAIN);
    } else if (is(n, "fieldset")) {  // 2px aside, a 2px frame, 0.35em 0.75em 0.625em in it
        const int em = UI::Font::sizeOf(lv_obj_get_style_text_font(b, LV_PART_MAIN));
        lv_obj_set_style_margin_left(b, 2, LV_PART_MAIN);
        lv_obj_set_style_margin_right(b, 2, LV_PART_MAIN);
        lv_obj_set_style_border_width(b, 2, LV_PART_MAIN);
        lv_obj_set_style_border_color(b, lv_color_hex(kRule), LV_PART_MAIN);
        lv_obj_set_style_pad_top(b, (em * 35 + 50) / 100, LV_PART_MAIN);
        lv_obj_set_style_pad_left(b, (em * 75 + 50) / 100, LV_PART_MAIN);
        lv_obj_set_style_pad_right(b, (em * 75 + 50) / 100, LV_PART_MAIN);
        lv_obj_set_style_pad_bottom(b, (em * 625 + 500) / 1000, LV_PART_MAIN);
    } else if (is(n, "address")) {  // italic, as in a browser
        const lv_font_t* f = lv_obj_get_style_text_font(b, LV_PART_MAIN);
        setFace(b, UI::Font::get(UI::Font::sizeOf(f), UI::Font::isBold(f), true, UI::Font::familyOf(f)));
    } else if (is(n, "center")) {
        lv_obj_set_style_text_align(b, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    }
    applyGlobal(t, b);
    if (!is(n, "fieldset")) {
        renderInto(t, b, ctx);
        return;
    }
    renderFieldset(t, b, ctx);
}

// ---- Lists ----

P::String roman(int v, bool upper) {
    static const struct { int v; const char* s; } kR[] = {{1000, "m"}, {900, "cm"}, {500, "d"}, {400, "cd"},
                                                         {100, "c"},  {90, "xc"},  {50, "l"},  {40, "xl"},
                                                         {10, "x"},   {9, "ix"},   {5, "v"},   {4, "iv"},
                                                         {1, "i"}};
    P::String r;
    for (const auto& e : kR) {
        while (v >= e.v) {
            r += e.s;
            v -= e.v;
        }
    }
    if (upper) for (auto& c : r) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
    return r;
}

P::String olMarker(int n, char type) {
    if ((type == 'a' || type == 'A') && n > 0) {
        P::String s;
        for (int v = n; v > 0; v = (v - 1) / 26) s.insert(s.begin(), static_cast<char>((type == 'a' ? 'a' : 'A') + (v - 1) % 26));
        return s + ".";
    }
    if ((type == 'i' || type == 'I') && n > 0) return roman(n, type == 'I') + ".";
    return decimal(n) + ".";
}

void alignMarker(lv_obj_t* row, lv_obj_t* marker) {
    const int32_t leading = UI::cssLeading(row);
    setPx(marker, LV_STYLE_PAD_TOP, leading / 2);
    setPx(marker, LV_STYLE_PAD_BOTTOM, leading - leading / 2);
}

// What an item draws out of its box: its marker, in the list's padding (LVGL draws the children of
// an object only so far out of it)
void markerRoom(lv_event_t* e) {
    if (lv_event_get_code(e) == LV_EVENT_REFR_EXT_DRAW_SIZE) {
        lv_event_set_ext_draw_size(e, kListPad + kMarkerGap);
        return;
    }
    if (lv_event_get_code(e) != LV_EVENT_STYLE_CHANGED)
        return;
    // The marker follows the first line and must not make a tight line taller.
    auto* row = static_cast<lv_obj_t*>(lv_event_get_current_target(e));
    auto* marker = lv_obj_get_child(row, 0);
    if (!marker)
        return;
    alignMarker(row, marker);
}

// An item: its marker outside it, in the list's padding, as a browser's list-style-position:
// outside; the item is as wide as the list's content
[[gnu::noinline]] void listItem(const TagRef& li, lv_obj_t* parent, const LayoutContext& ctx, const P::String& marker) {
    lv_obj_t* row = plainObj(parent);
    lv_obj_set_width(row, lv_pct(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    UI::letOverflow(row);
    lv_obj_add_event_cb(row, markerRoom, LV_EVENT_ALL, nullptr);
    lv_obj_refresh_ext_draw_size(row);
    lv_obj_t* m = lv_label_create(row);
    lv_label_set_text(m, marker.c_str());
    lv_obj_set_style_text_color(m, lv_color_hex(kDim), LV_PART_MAIN);
    lv_obj_add_flag(m, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_width(m, kListPad);  // the padding it sits in: a longer marker goes on out of it
    const bool rtl = rtlIn(li, parent);
    lv_obj_set_style_text_align(m, rtl ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_align(m, rtl ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_TOP_LEFT, rtl ? kListPad + kMarkerGap : -(kListPad + kMarkerGap), 0);
    lv_obj_t* body = newBox(row);
    lv_obj_set_width(body, 0);
    lv_obj_set_flex_grow(body, 1);
    applyGlobal(li, row);
    alignMarker(row, m);
    boxes.setContent(row, body);
    if (boxes.contains(parent))
        noteObj(parent, row, 0, 0);
    LayoutContext inner = ctx;
    inner.listDepth = ctx.listDepth + 1;
    renderInto(li, body, inner);
}

// An entry of a list as listElement builds it: the tag and, for an <li>, its marker. Read before any
// of them is built, so that the strings and tags of the reading are not on the stack while the items
// build theirs, nested lists among them
struct ListEntry {
    TagRef tag;
    P::String marker;  // empty: not an <li>, a list nested straight in the list or other content
};

[[gnu::noinline]] lv_obj_t* listBox(const TagRef& t, lv_obj_t* box) {
    lv_obj_t* lb = newBox(box);
    boxes.margins(lb).list = true;
    // 40px on the side its lines start, every list, nested ones too: the markers sit in it
    if (rtlIn(t, box)) lv_obj_set_style_pad_right(lb, kListPad, LV_PART_MAIN);
    else lv_obj_set_style_pad_left(lb, kListPad, LV_PART_MAIN);
    applyGlobal(t, lb);
    return lb;
}

[[gnu::noinline]] P::Array<ListEntry> listEntries(const TagRef& t, const LayoutContext& ctx) {
    const bool ordered = is(t.name, "ol");
    P::String type = attr(t, "type");
    const char ty = type.empty() ? '1' : type[0];
    const bool reversed = has(t, "reversed");

    P::Array<TagRef> items;
    for (const char* p = t.cstart; p < t.cend;) {
        p = static_cast<const char*>(memchr(p, '<', t.cend - p));
        if (!p) break;
        TagRef c;
        if (p + 1 < t.cend && isalpha(static_cast<unsigned char>(p[1])) && readTag(p, t.cend, c)) {
            items.push_back(c);
            p = c.next;
        } else {
            ++p;
        }
    }
    int count = 0;
    for (const auto& c : items) count += is(c.name, "li");
    int n = static_cast<int>(attrNum(t.astart, t.aend, "start", reversed ? count : 1));
    // • – › : glyphs the Ubuntu fonts have (no ◦ or ▪ in flash)
    static const char* const kBullets[] = {"\xE2\x80\xA2", "\xE2\x80\x93", "\xE2\x80\xBA"};
    P::Array<ListEntry> entries;
    for (const auto& c : items) {
        if (!is(c.name, "li")) {
            entries.push_back(ListEntry{c, {}});
            continue;
        }
        if (!attr(c, "value").empty())
            n = atoi(attr(c, "value").c_str());
        entries.push_back(ListEntry{c, ordered ? olMarker(n, ty) : P::String(kBullets[ctx.listDepth % 3])});
        n += reversed ? -1 : 1;
    }
    return entries;
}

// Inline and floated list items form a line without list markers.
// The normal full-width anonymous line inside each item would otherwise
// take the whole row. Size it from the words and controls it contains.
void shrinkLine(lv_obj_t* box) {
    for (uint32_t i = 0; i < lv_obj_get_child_count(box); ++i) {
        auto* child = lv_obj_get_child(box, i);
        if (lv_obj_get_style_width(child, 0) != lv_pct(100))
            continue;
        lv_obj_set_width(child, LV_SIZE_CONTENT);
#if LV_USE_SPAN
        if (lv_obj_check_type(child, &lv_spangroup_class))
            lv_spangroup_set_mode(child, LV_SPAN_MODE_EXPAND);
#endif
        shrinkLine(child);
    }
}

[[gnu::noinline]] bool inlineItem(const TagRef& li, lv_obj_t* lb, const LayoutContext& ctx) {
    bool floated = false, right = false, line = false, hidden = false, block = false;
    for (const auto& d : textDecls(li)) {
        if (d.name == "float") {
            right = sameNoCase(d.value, "right");
            floated = right || sameNoCase(d.value, "left");
        } else if (d.name == "display") {
            block = sameNoCase(d.value, "block");
            line = sameNoCase(d.value, "inline") || sameNoCase(d.value, "inline-block");
            hidden = sameNoCase(d.value, "none");
        }
    }
    const auto flow = lv_obj_get_style_flex_flow(lb, 0);
    const bool row = flow == LV_FLEX_FLOW_ROW || flow == LV_FLEX_FLOW_ROW_WRAP;
    if (block && !floated && !row) {
        auto* item = newBox(lb);
        applyGlobal(li, item);
        renderInto(li, item, ctx);
        noteObj(lb, item, 0, 0);
        return true;
    }
    if (hidden || (!floated && !line && !row))
        return false;
    if (!row)
        lv_obj_set_flex_flow(lb, LV_FLEX_FLOW_ROW_WRAP);
    auto* item = newBox(lb);
    lv_obj_set_width(item, LV_SIZE_CONTENT);
    applyGlobal(li, item);
    renderInto(li, item, ctx);
    if (lv_obj_get_style_width(item, 0) == LV_SIZE_CONTENT)
        shrinkLine(item);
    if (right) {
        lv_obj_set_flex_grow(item, 1);
        lv_obj_set_flex_align(item, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    }
    return true;
}

[[gnu::noinline]] void listElement(const TagRef& t, lv_obj_t* box, const LayoutContext& ctx) {
    lv_obj_t* lb = listBox(t, box);
    const P::Array<ListEntry> entries = listEntries(t, ctx);
    Inside in(t);
    LayoutContext inside = ctx;
    inside.listDepth = ctx.listDepth + 1;
    for (const ListEntry& e : entries) {
        if (e.marker.empty()) {  // a list nested straight in a list, or other content
            const uint32_t from = lv_obj_get_child_count(lb);
            renderBlock(e.tag, lb, ctx);
            noteBlock(e.tag, lb, from, inside);
            continue;
        }
        const bool horizontal = g_core.app().isHtmlDocument() && inlineItem(e.tag, lb, inside);
        if (!horizontal)
            listItem(e.tag, lb, ctx, e.marker);
    }
    if (UI::cssFloated(box) && !UI::cssFlexContainer(lb)) {
        const uint32_t count = lv_obj_get_child_count(lb);
        bool floats = count > 0;
        for (uint32_t i = 0; floats && i < count; ++i)
            floats = UI::cssFloated(lv_obj_get_child(lb, i));
        boxes.margins(lb).floatedItems = floats;
    }
    collapse(lb);
}

// ---- Rules, images, preformatted ----

[[gnu::noinline]] void hrElement(const TagRef& t, lv_obj_t* box) {
    lv_obj_t* hr = plainObj(box);
    // The browser's rule is an empty box with a 1px border on both sides.
    lv_obj_set_size(hr, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_style_border_width(hr, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(hr, lv_color_hex(kRule), LV_PART_MAIN);
    lv_obj_add_flag(hr, HtmlFlow::kAutoLeft);
    lv_obj_add_flag(hr, HtmlFlow::kAutoRight);
    applyGlobal(t, hr);
}

// Resolve an image's containing width before the inline row has a layout.
// A fluid clamp may combine a constant and a viewport-relative term.
bool imageLength(std::string_view value, int basis, int32_t& result, int depth = 0) {
    if (depth > 4)
        return false;
    if (value.substr(0, 4) == "min(" && value.back() == ')') {
        int32_t limit = INT32_MAX;
        const auto parts = UI::cssList(value.substr(4, value.size() - 5));
        for (const auto& part : parts) {
            int32_t px = 0;
            if (!imageLength(part, basis, px, depth + 1))
                return false;
            limit = std::min(limit, px);
        }
        result = limit;
        return !parts.empty();
    }
    // A responsive length scaled by a unitless aspect ratio.
    const bool calc = value.substr(0, 5) == "calc(" && value.back() == ')';
    if (calc) {
        const auto parts = UI::cssParts(value.substr(5, value.size() - 6));
        int32_t px = 0;
        const bool product = parts.size() == 3 && parts[1] == "*" &&
                             imageLength(parts[0], basis, px, depth + 1);
        if (!product)
            return false;
        size_t i = 0;
        float a = 0, b = 1;
        const auto ratio = parts[2];
        if (!UI::cssNumber(ratio, i, a))
            return false;
        const bool divisor = i < ratio.size() && ratio[i] == '/';
        if (divisor) {
            ++i;
            if (!UI::cssNumber(ratio, i, b) || b == 0)
                return false;
        }
        const float width = px * a / b;
        const bool valid = i == ratio.size() && width >= 0 && width <= 4096;
        if (valid)
            result = static_cast<int32_t>(width + 0.5f);
        return valid;
    }
    if (UI::cssCoord(value, 16, basis, result))
        return true;
    if (value.substr(0, 6) != "clamp(" || value.back() != ')')
        return false;
    const auto parts = UI::cssList(value.substr(6, value.size() - 7));
    int32_t low, mid, high;
    const bool bounds = parts.size() == 3 && UI::cssCoord(parts[0], 16, basis, low) &&
                        UI::cssCoord(parts[2], 16, basis, high);
    if (!bounds)
        return false;
    if (!UI::cssCoord(parts[1], 16, basis, mid)) {
        const auto sum = UI::cssParts(parts[1]);
        int32_t a, b;
        const bool pair = sum.size() == 3 && (sum[1] == "+" || sum[1] == "-") &&
                          UI::cssCoord(sum[0], 16, basis, a) && UI::cssCoord(sum[2], 16, basis, b);
        if (!pair)
            return false;
        const int64_t total = sum[1] == "+" ? int64_t(a) + b : int64_t(a) - b;
        mid = std::clamp<int64_t>(total, INT32_MIN, INT32_MAX);
    }
    result = std::max(low, std::min(mid, high));
    return true;
}

// Percentages use the containing block, not the full viewport. An inline
// wrapper may describe its size in CSS before LVGL has laid out its box.
[[gnu::noinline]] int imageBasis(lv_obj_t* box = nullptr, bool vertical = false) {
    const auto& ancestors = UI::CssScope::ancestors();
    const int screen = vertical ? UI::WebView::height() : UI::WebView::width();
    int basis = screen;
    int64_t inset = 0;
    for (auto* p = box; p; p = lv_obj_get_parent(p)) {
        // An unfinished wrapper still has the LVGL class default size.
        // Only a size set by layout can define a percentage basis.
        lv_style_value_t sizeProp{};
        const auto prop = vertical ? LV_STYLE_HEIGHT : LV_STYLE_WIDTH;
        const auto status = lv_obj_get_local_style_prop(p, prop, &sizeProp, LV_PART_MAIN);
        if (status != LV_STYLE_RES_FOUND)
            continue;
        const auto size = sizeProp.num;
        // Full-width wrappers pass only their content width down to
        // children. Auto heights do not constrain percentage heights.
        const bool definite = size > 0 && size <= 4096;
        if (!vertical && (definite || size == lv_pct(100))) {
            inset += lv_obj_get_style_space_left(p, 0) + lv_obj_get_style_space_right(p, 0);
        }
        if (definite) {
            basis = size;
            break;
        }
    }
    basis = std::clamp<int64_t>(basis - inset, 1, 4096);
    if (ancestors.empty())
        return basis;
    const auto& parent = ancestors.back();
    std::string_view style;
    UI::Css::findAttr(parent.attrs, "style", style);
    int result = basis;
    for (const auto& decl : UI::Css::instance().cascade(parent, style)) {
        const bool horizontal = decl.name == "width" || decl.name == "inline-size";
        const bool block = decl.name == "height" || decl.name == "block-size";
        if (vertical ? !block : !horizontal)
            continue;
        int32_t px = 0;
        if (imageLength(decl.value, screen, px) && px > 0)
            result = std::min<int32_t>(px, 4096);
    }
    return result;
}

[[gnu::noinline]] void imgElement(const TagRef& t, lv_obj_t* parent, P::String src = {}) {
    if (src.empty())
        src = UI::WebView::imageSource(UI::Attrs(rawAttrs(t)));
    if (src.empty()) {
        P::String alt = attr(t, "alt");
        if (!alt.empty()) {
            lv_obj_t* l = lv_label_create(parent);
            lv_label_set_text(l, alt.c_str());
            lv_obj_set_style_text_color(l, lv_color_hex(kDim), LV_PART_MAIN);
            applyGlobal(t, l);
        }
        return;
    }
    // HTML attributes → TelaOS <image>
    P::String a = " src=\"" + src + "\"";
    P::String w = attr(t, "width"), h = attr(t, "height"), oc = attr(t, "onclick"), id = attr(t, "id");
    if (w.empty())
        w = attr(t, "w");
    if (h.empty())
        h = attr(t, "h");
    int32_t maxWidth = 0, maxHeight = 0;
    bool cover = false, top = false, middle = false;
    int containerWidth = 0, containerHeight = 0;
    P::Array<UI::CssDecl> margins;
    for (auto& decl : textDecls(t)) {
        if (decl.name.compare(0, 6, "margin") == 0) {
            margins.push_back(std::move(decl));
            continue;
        }
        if (decl.name == "vertical-align")
            middle = sameNoCase(decl.value, "middle");
        if (decl.name == "object-fit")
            cover = decl.value == "cover";
        if (decl.name == "object-position") {
            const auto parts = UI::cssParts(decl.value);
            top = !parts.empty() && (parts.back() == "0" || parts.back() == "0%" || parts.back() == "top");
        }
        const bool maxX = decl.name == "max-width" || decl.name == "max-inline-size";
        const bool maxY = decl.name == "max-height" || decl.name == "max-block-size";
        const bool width = decl.name == "width" || decl.name == "inline-size" || maxX;
        const bool height = decl.name == "height" || decl.name == "block-size" || maxY;
        if (!width && !height)
            continue;
        auto& value = width ? w : h;
        auto& container = width ? containerWidth : containerHeight;
        const bool relative = decl.value.find('%') != P::String::npos;
        if (relative && !container)
            container = imageBasis(parent, height);
        const int basis = relative ? container : width ? UI::WebView::width() : UI::WebView::height();
        int32_t px = 0;
        if (maxX || maxY) {
            if (imageLength(decl.value, basis, px) && px > 0)
                (maxX ? maxWidth : maxHeight) = std::min<int32_t>(px, 4096);
            continue;
        }
        if (decl.value == "auto")
            value.clear();
        else if (imageLength(decl.value, basis, px) && px > 0)
            value = std::to_string(std::min<int32_t>(px, 4096)).c_str();
    }
    // Resolve the constrained viewport before SVG rasterisation. Shrinking
    // an already letterboxed canvas squashes its contents.
    int32_t pixels = 0;
    const bool cap = maxWidth > 0 && !h.empty() && UI::cssLength(w, 16, pixels) && pixels > maxWidth;
    if (cap)
        w = std::to_string(maxWidth).c_str();
    if (maxHeight)
        a += " max-h=\"" + decimal(maxHeight) + "\"";
    if (cover)
        a += top ? " fit=\"cover-top\"" : " fit=\"cover\"";
    if (!w.empty()) a += " w=\"" + w + "\"";
    if (!h.empty()) a += " h=\"" + h + "\"";
    if (!oc.empty()) a += " onclick=\"" + oc + "\"";
    if (const P::String alt = attr(t, "alt"); !alt.empty()) a += " alt=\"" + alt + "\"";  // shown if the file is not there
    if (!id.empty()) a += " id=\"" + id + "\"";
    UI::Dom::As as(t.name, rawAttrs(t));  // for scripts it stays the <img> it is
    const auto before = lv_obj_get_child_count(parent);
    create_image(a.c_str(), a.c_str() + a.size(), parent, true);
    if (lv_obj_get_child_count(parent) <= before)
        return;
    // When loading fails the widget is ordinary alternative text.
    auto* rendered = lv_obj_get_child(parent, -1);
    if (middle && !lv_obj_check_type(rendered, &lv_label_class))
        UI::markMiddle(rendered);
    if (!margins.empty()) {
        const auto em = UI::Font::sizeOf(lv_obj_get_style_text_font(parent, 0));
        UI::applyCssBox(lv_obj_get_child(parent, -1), margins, em);
    }
#ifndef LVGL_MOCK_ENABLED
    if (maxWidth > 0) {
        auto* img = lv_obj_get_child(parent, -1);
        if (!img || !lv_obj_has_class(img, &lv_image_class))
            return;
        // Prefer the CSS box to the texture, which may have been downsampled.
        int32_t x = lv_obj_get_style_width(img, 0), y = lv_obj_get_style_height(img, 0);
        if (x == LV_SIZE_CONTENT || y == LV_SIZE_CONTENT) {
            lv_image_header_t info{};
            const auto code = lv_image_decoder_get_info(lv_image_get_src(img), &info);
            if (code != LV_RESULT_OK)
                return;
            x = info.w;
            y = info.h;
        }
        if (x > maxWidth && y > 0 && x <= 4096 && y <= 4096) {
            const int height = h.empty() ? std::max(1, (y*maxWidth + x/2)/x) : y;
            // LVGL skips scale calculation if the alignment is unchanged.
            lv_image_set_inner_align(img, LV_IMAGE_ALIGN_CENTER);
            lv_obj_set_size(img, maxWidth, height);
            lv_obj_update_layout(img);
            lv_image_set_inner_align(img, LV_IMAGE_ALIGN_STRETCH);
        }
    }
#endif
}

[[gnu::noinline]] void preElement(const TagRef& t, lv_obj_t* box, const LayoutContext& ctx) {
    const char* s = t.cstart;
    if (s < t.cend && *s == '\r') ++s;
    if (s < t.cend && *s == '\n') ++s;  // a newline right after <pre> is not content
    if (is(t.name, "pre") || is(t.name, "listing")) {  // <listing> = old <pre>
        LayoutContext pre = ctx;
        pre.pre = true;
        Inside in(t);
        TextLook look;
        look.mono = true;
        Seg seg(box, pre, &t, look);
        walk(s, t.cend, seg, plainStyle(), true);
        seg.flush();
        return;
    }
    P::String raw(s, t.cend - s);  // xmp, plaintext: literal, tags included
    while (!raw.empty() && (raw.back() == '\n' || raw.back() == ' ')) raw.pop_back();
    lv_obj_t* l = newTextLabel(box, raw.c_str());
    applyGlobal(t, l);
}

[[gnu::noinline]] void marqueeElement(const TagRef& t, lv_obj_t* box) {
    Seg tmp(nullptr, defaultContext);
    {
        Inside in(t);
        walk(t.cstart, t.cend, tmp, plainStyle(), true);
    }
    P::String text;
    for (const auto& it : tmp.items()) text += it.text;
    lv_obj_t* l = lv_label_create(box);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_label_set_text(l, text.c_str());
    applyGlobal(t, l);
}

// ---- Forms ----

#if !defined(LVGL_MOCK_ENABLED)
// The box of a checkbox or radio HTML lays out, as a browser draws it: it fills the input, 13x13
// unless CSS sizes it (a box that is not square is the square of its smaller side, in the
// middle), and its mark, a tick or in a radio a dot, is drawn to its size. lv_checkbox's own box
// is the line of its font beside a text, and its mark a glyph of the theme's font, 8px. The look
// of the box is the theme's and CSS's for the indicator: lv_checkbox is the base class
void drawHtmlBox(lv_event_t* e) {
    auto* cb = static_cast<lv_obj_t*>(lv_event_get_current_target(e));
    lv_area_t box;
    lv_obj_get_content_coords(cb, &box);  // inside a border and padding CSS gives the input
    const int32_t w = lv_area_get_width(&box), h = lv_area_get_height(&box), side = LV_MIN(w, h);
    if (side <= 0)
        return;
    box.x1 += (w - side) / 2;
    box.y1 += (h - side) / 2;
    box.x2 = box.x1 + side - 1;
    box.y2 = box.y1 + side - 1;
    lv_area_increase(&box, lv_obj_get_style_transform_width(cb, LV_PART_INDICATOR),
                     lv_obj_get_style_transform_height(cb, LV_PART_INDICATOR));  // the theme's, pressed
    lv_layer_t* layer = lv_event_get_layer(e);
    lv_draw_rect_dsc_t look;
    lv_draw_rect_dsc_init(&look);
    lv_obj_init_draw_rect_dsc(cb, LV_PART_INDICATOR, &look);
    look.bg_image_src = nullptr;  // the theme's mark
    lv_draw_rect(layer, &look, &box);
    if (!lv_obj_has_state(cb, LV_STATE_CHECKED))
        return;

    const int32_t s = lv_area_get_width(&box);
    const lv_color_t color = lv_obj_get_style_text_color_filtered(cb, LV_PART_INDICATOR);  // the glyph's
    const lv_opa_t opa = lv_obj_get_style_opa_recursive(cb, LV_PART_INDICATOR);
    const auto* tg = forms.toggle(cb);
    if (tg && tg->radio) {
        const int32_t r = LV_MAX(1, s / 5), cx = (box.x1 + box.x2) / 2, cy = (box.y1 + box.y2) / 2;
        lv_draw_rect_dsc_t dot;
        lv_draw_rect_dsc_init(&dot);
        dot.bg_color = color;
        dot.bg_opa = opa;
        dot.radius = LV_RADIUS_CIRCLE;
        const lv_area_t a = {cx - r, cy - r, cx + r, cy + r};
        lv_draw_rect(layer, &dot, &a);
        return;
    }
    lv_draw_line_dsc_t tick;
    lv_draw_line_dsc_init(&tick);
    tick.color = color;
    tick.opa = opa;
    tick.width = LV_MAX(2, s / 6);
    tick.round_start = 1;
    tick.round_end = 1;
    const auto at = [&](int32_t x, int32_t y) {  // in hundredths of the box
        return lv_point_precise_t{static_cast<lv_value_precise_t>(box.x1 + s * x / 100),
                                  static_cast<lv_value_precise_t>(box.y1 + s * y / 100)};
    };
    tick.p1 = at(25, 52);
    tick.p2 = at(43, 70);
    lv_draw_line(layer, &tick);
    tick.p1 = tick.p2;
    tick.p2 = at(76, 32);
    lv_draw_line(layer, &tick);
}

void htmlBoxEvent(const lv_obj_class_t* cls, lv_event_t* e);

// lv_checkbox, drawn as a browser's box: its size and drawing are the class's, so a box costs
// nothing more than an lv_checkbox
const lv_obj_class_t kHtmlBox = [] {
    lv_obj_class_t c{};
    c.base_class = &lv_checkbox_class;
    c.event_cb = htmlBoxEvent;
    c.name = "checkbox";  // as lv_checkbox's, in the trees of the screens
    c.width_def = 13;
    c.height_def = 13;
    c.instance_size = sizeof(lv_checkbox_t);
    c.theme_inheritable = LV_OBJ_CLASS_THEME_INHERITABLE_TRUE;  // the theme's look of a checkbox
    return c;
}();

void htmlBoxEvent(const lv_obj_class_t* cls, lv_event_t* e) {
    (void)cls;
    const lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_DRAW_MAIN) {  // the input as lv_obj draws it (CSS's background, border), then the box
        if (lv_obj_event_base(&lv_checkbox_class, e) == LV_RESULT_OK)
            drawHtmlBox(e);
        return;
    }
    if (lv_obj_event_base(&kHtmlBox, e) != LV_RESULT_OK)  // lv_checkbox's
        return;
    if (code == LV_EVENT_GET_SELF_SIZE) {  // width: auto, as in a browser
        auto* p = static_cast<lv_point_t*>(lv_event_get_param(e));
        p->x = 13;
        p->y = 13;
    }
}
#endif

// A checkbox or radio without label=: a browser's box (kHtmlBox), no text
lv_obj_t* htmlBox(lv_obj_t* parent) {
#if !defined(LVGL_MOCK_ENABLED)
    lv_obj_t* cb = lv_obj_class_create_obj(&kHtmlBox, parent);
    lv_obj_class_init_obj(cb);
    lv_checkbox_set_text_static(cb, "");
#else
    lv_obj_t* cb = lv_checkbox_create(parent);
    lv_obj_set_size(cb, 13, 13);
    lv_checkbox_set_text(cb, "");
#endif
    return cb;
}

void checkboxElement(const TagRef& t, lv_obj_t* parent, bool radio) {
    const P::String label = attr(t, "label");
    lv_obj_t* cb = label.empty() ? htmlBox(parent) : lv_checkbox_create(parent);
    if (!label.empty()) {
        lv_checkbox_set_text(cb, label.c_str());
    } else {
        // The input is its box, as in HTML, and a browser's: 13x13, 3px 3px 3px 4px of margin
        // around a checkbox, 3px 3px 0 5px around a radio. An outline or a border from CSS goes
        // round the box; a finger has 15px more
        lv_obj_set_style_margin_top(cb, 3, LV_PART_MAIN);
        lv_obj_set_style_margin_right(cb, 3, LV_PART_MAIN);
        lv_obj_set_style_margin_bottom(cb, radio ? 0 : 3, LV_PART_MAIN);
        lv_obj_set_style_margin_left(cb, radio ? 5 : 4, LV_PART_MAIN);
        fingerRoom(cb, ClickArea::CHECKBOX, true);
    }
    if (radio) lv_obj_set_style_radius(cb, LV_RADIUS_CIRCLE, LV_PART_MAIN);  // its ring is round too
    Toggle tg;
    tg.bind = attr(t, "bind");
    tg.onchange = attr(t, "onchange");
    tg.name = attr(t, "name");
    tg.radio = radio;
    tg.viewport = g_core.app().viewport;
    bool checked = has(t, "checked");
    if (!tg.bind.empty()) {
        P::String v = g_core.store().getString(tg.bind);
        checked = (v == "true" || v == "1");
    }
    if (checked) lv_obj_add_state(cb, LV_STATE_CHECKED);
    if (has(t, "disabled")) lv_obj_add_state(cb, LV_STATE_DISABLED);
#if !defined(LVGL_MOCK_ENABLED)
    if (radio) lv_obj_set_style_radius(cb, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
#endif
    forms.track(cb, std::move(tg));
    applyGlobal(t, cb);
}

// A boolean attribute (`readonly`, `disabled`) passed on to a TelaOS builder
P::String flagFor(const TagRef& t, const char* name) {
    if (!has(t, name)) return "";
    const P::String v = attr(t, name);
    return P::String(" ") + name + "=\"" + (v.empty() ? P::String("true") : v) + "\"";
}

// Find the textarea a TelaOS input builder just created in parent
lv_obj_t* lastTextarea(lv_obj_t* parent) {
    lv_obj_t* last = lv_obj_get_child(parent, -1);
    if (!last) return nullptr;
    if (lv_obj_check_type(last, &lv_textarea_class)) return last;
    for (int i = static_cast<int>(lv_obj_get_child_count(last)) - 1; i >= 0; --i) {
        lv_obj_t* c = lv_obj_get_child(last, i);
        if (c && lv_obj_check_type(c, &lv_textarea_class)) return c;
    }
    return nullptr;
}

P::String keepAttrs(const TagRef& t, std::initializer_list<const char*> names) {
    P::String a;
    for (const char* n : names) {
        P::String v = attr(t, n);
        if (!v.empty()) a += P::String(" ") + n + "=\"" + v + "\"";
    }
    return a;
}

void inputElement(const TagRef& t, lv_obj_t* parent) {
    const P::String type = lower(attr(t, "type"));
    if (type == "hidden") {
        // A successful form control without a visual widget.
        if (g_core.app().viewport && UI::Dom::enter(t.name, rawAttrs(t)))
            UI::Dom::leave();
        return;
    }
    if (type == "checkbox" || type == "radio") {
        checkboxElement(t, parent, type == "radio");
        return;
    }
    if (type == "range") {
        P::String a = keepAttrs(t, {"id", "class", "min", "max", "step", "bind", "onchange", "w", "h"}) +
                      flagFor(t, "disabled");
        if (attr(t, "min").empty()) a += " min=\"0\"";
        if (attr(t, "max").empty()) a += " max=\"100\"";
        {
            UI::Dom::As as(t.name, rawAttrs(t));
            create_slider(a.c_str(), a.c_str() + a.size(), parent);
        }
        lv_obj_t* s = lv_obj_get_child(parent, -1);
        if (s && attr(t, "bind").empty() && !attr(t, "value").empty()) {
            const int32_t value = atoi(attr(t, "value").c_str());
            lv_slider_set_value(s, snapToStep(value, atoi(attr(t, "min").c_str()), atoi(attr(t, "step").c_str())),
                                LV_ANIM_OFF);
        }
        return;
    }
    if (type == "button" || type == "submit" || type == "reset") {
        P::String label = attr(t, "value");
        if (label.empty()) label = type == "submit" ? "Submit" : type == "reset" ? "Reset" : "";
        P::String a = keepAttrs(t, {"id", "class", "onclick", "href", "w", "h", "bgcolor", "color"}) +
                      flagFor(t, "disabled");
        UI::Dom::As as(t.name, rawAttrs(t));
        create_button(a.c_str(), a.c_str() + a.size(), label.c_str(), parent);
        return;
    }
    if (type == "image") {
        imgElement(t, parent);
        return;
    }
    // text-like: text, password, email, search, tel, url, number, date, time, color, file...
    P::String a = keepAttrs(t, {"id", "class", "bind", "placeholder", "onchange", "oninput", "onenter", "onblur",
                                "w", "h", "bgcolor", "color", "maxlength", "size"}) +
                  flagFor(t, "readonly") + flagFor(t, "disabled");
    if (type == "password") a += " password=\"true\"";
    {
        UI::Dom::As as(t.name, rawAttrs(t));
        create_input(a.c_str(), a.c_str() + a.size(), "", parent);
    }
    if (attr(t, "bind").empty() && !attr(t, "value").empty()) {
        if (lv_obj_t* ta = lastTextarea(parent)) {
            const auto value = UI::StringUtils::decodeEntities(attr(t, "value"), UI::StringUtils::EntityContext::Attribute);
            lv_textarea_set_text(ta, value.c_str());
        }
    }
}

void textareaElement(const TagRef& t, lv_obj_t* parent) {
    // the size: a browser's, from cols= and rows= (create_input), unless w= or h= says
    P::String a = keepAttrs(t, {"id", "class", "bind", "placeholder", "onchange", "oninput", "onblur", "w", "h",
                                "bgcolor", "color", "maxlength", "cols", "rows"}) +
                  flagFor(t, "readonly") + flagFor(t, "disabled");
    a += " multiline=\"true\"";
    {
        UI::Dom::As as(t.name, rawAttrs(t));
        create_input(a.c_str(), a.c_str() + a.size(), "", parent);
    }
    if (attr(t, "bind").empty() && t.cend > t.cstart) {
        P::String text;
        const char* s = t.cstart;
        if (*s == '\n') ++s;
        for (const char* p = s; p < t.cend;) {
            if (*p == '&') p = decodeEntity(p, t.cend, text);
            else text += *p++;
        }
        if (lv_obj_t* ta = lastTextarea(parent)) lv_textarea_set_text(ta, text.c_str());
    }
}

void barElement(const TagRef& t, lv_obj_t* parent, bool meter) {
    lv_obj_t* b = lv_bar_create(parent);
    P::String w = attr(t, "width");
    if (w.empty())
        w = attr(t, "w");
    // inline, a browser's size: progress 10em, meter 5em, both 1em high. The bar is drawn 10px high
    // in the middle of its 16 (transform_height), as before
    lv_obj_set_size(b, w.empty() ? (meter ? 80 : 160) : parse_size(w.c_str()), 16);
    lv_obj_set_style_transform_height(b, -3, LV_PART_MAIN);
    lv_obj_set_style_transform_height(b, -3, LV_PART_INDICATOR);
    const double mn = meter ? attrNum(t.astart, t.aend, "min", 0) : 0;
    const double mx = attrNum(t.astart, t.aend, "max", meter ? 1 : 1);
    const double v = attrNum(t.astart, t.aend, "value", mn);
    const double span = (mx > mn) ? (mx - mn) : 1;
    lv_bar_set_range(b, 0, 1000);
    lv_bar_set_value(b, static_cast<int32_t>((v - mn) / span * 1000 + 0.5), LV_ANIM_OFF);
    uint32_t color = kAccent;
    if (meter) {
        // HTML: low and high cut [min, max] in three parts; the part with optimum (the middle by
        // default) is good, the next one not so good, the far one bad. A value on a boundary
        // counts in the part nearer the optimum, as browsers draw it.
        const auto clamp = [](double x, double a, double b) { return x < a ? a : x > b ? b : x; };
        const double top = mx > mn ? mx : mn;
        const double val = clamp(v, mn, top);
        const double lo = clamp(attrNum(t.astart, t.aend, "low", mn), mn, top);
        const double hi = clamp(attrNum(t.astart, t.aend, "high", top), lo, top);
        const double opt = clamp(attrNum(t.astart, t.aend, "optimum", (mn + top) / 2), mn, top);
        int far;  // parts from the optimum's to the value's
        if (opt < lo) far = val <= lo ? 0 : val <= hi ? 1 : 2;
        else if (opt > hi) far = val >= hi ? 0 : val >= lo ? 1 : 2;
        else far = (val >= lo && val <= hi) ? 0 : 1;
        color = far == 0 ? kCode : far == 1 ? kMark : kBad;
    }
    lv_obj_set_style_radius(b, 5, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(kRule), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(b, 5, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_INDICATOR);
    applyGlobal(t, b);
}

// ---- Interactive: details/summary, dialog ----

struct Fold {
    lv_obj_t* body;
    lv_obj_t* marker;
};

void onFoldClick(lv_event_t* e) {
    if (UI::Dom::defaultPrevented(e)) return;  // a listener keeps <details> as it is
    auto* f = static_cast<Fold*>(lv_event_get_user_data(e));
    const bool open = lv_obj_has_flag(f->body, LV_OBJ_FLAG_HIDDEN);
    if (open) lv_obj_clear_flag(f->body, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(f->body, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(f->marker, open ? "\xE2\x80\x93" : "+");  // – / +
}

void onFoldDelete(lv_event_t* e) { delete static_cast<Fold*>(lv_event_get_user_data(e)); }

bool findChild(const TagRef& t, const char* name, TagRef& out) {
    for (const char* p = t.cstart; p < t.cend;) {
        p = static_cast<const char*>(memchr(p, '<', t.cend - p));
        if (!p) return false;
        if (p + 1 < t.cend && isalpha(static_cast<unsigned char>(p[1])) && readTag(p, t.cend, out)) {
            if (is(out.name, name)) return true;
            p = out.next;
        } else {
            ++p;
        }
    }
    return false;
}

// The marker of a <summary> inside it, before its text, as a browser's list-style: inside: the
// room it takes is a browser's disclosure marker and the space after it, 1.06em (16.94px in 16px)
void summaryMarker(lv_obj_t* marker, lv_obj_t* text, bool rtl) {
    if (!text) return;
    const lv_font_t* font = lv_obj_get_style_text_font(text, LV_PART_MAIN);
    lv_obj_set_style_text_font(marker, font, LV_PART_MAIN);
    const int room = (UI::Font::sizeOf(font) * 106 + 50) / 100;
    const int before = rtl ? lv_obj_get_style_pad_right(text, LV_PART_MAIN) : lv_obj_get_style_pad_left(text, LV_PART_MAIN);
    if (rtl) lv_obj_set_style_pad_right(text, before + room, LV_PART_MAIN);
    else lv_obj_set_style_pad_left(text, before + room, LV_PART_MAIN);
    lv_obj_align(marker, rtl ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_TOP_LEFT, rtl ? -before : before,
                 lv_obj_get_style_pad_top(text, LV_PART_MAIN));
}

[[gnu::noinline]] void detailsElement(const TagRef& t, lv_obj_t* box, const LayoutContext& ctx) {
    lv_obj_t* d = newBox(box);
    applyGlobal(t, d);
    const bool open = has(t, "open");
    const bool rtl = rtlIn(t, box);

    // The summary's line: its text from the line's start, the marker over the room it leaves
    lv_obj_t* head = plainObj(d);
    lv_obj_set_width(head, lv_pct(100));
    lv_obj_set_height(head, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_COLUMN);
    UI::letOverflow(head);
    lv_obj_t* title = newBox(head);
    boxes.setContent(head, title);  // its text is the summary's, without the marker
    lv_obj_t* marker = lv_label_create(head);
    lv_obj_add_flag(marker, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_label_set_text(marker, open ? "\xE2\x80\x93" : "+");
    lv_obj_set_style_text_color(marker, lv_color_hex(kAccent), LV_PART_MAIN);

    Inside in(t);
    TagRef sum;
    const bool hasSummary = findChild(t, "summary", sum);
    if (hasSummary) {
        Inside inSummary(sum);
        Seg seg(title, ctx, &sum, TextLook{});
        walk(sum.cstart, sum.cend, seg, plainStyle(), true);
        seg.flush();
    } else {
        newTextLabel(title, "Details");
    }
    summaryMarker(marker, lv_obj_get_child(title, 0), rtl);

    lv_obj_t* body = newBox(d);  // no indent, as in a browser
    if (!open) lv_obj_add_flag(body, LV_OBJ_FLAG_HIDDEN);
    Seg seg(body, ctx);
    if (hasSummary) {
        walk(t.cstart, sum.src, seg, plainStyle(), false);
        walk(sum.next, t.cend, seg, plainStyle(), false);
    } else {
        walk(t.cstart, t.cend, seg, plainStyle(), false);
    }
    seg.flush();
    collapse(title);
    collapse(body);
    collapse(d);

    auto* fold = new Fold{body, marker};
    lv_obj_add_flag(head, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(head, onFoldClick, LV_EVENT_CLICKED, fold);
    lv_obj_add_event_cb(head, onFoldDelete, LV_EVENT_DELETE, fold);
}

void onDialogClose(lv_event_t* e) {
    if (UI::Dom::defaultPrevented(e)) return;  // a listener keeps the dialog open
    lv_obj_add_flag(static_cast<lv_obj_t*>(lv_event_get_user_data(e)), LV_OBJ_FLAG_HIDDEN);
}

void closeButtons(lv_obj_t* o, lv_obj_t* back) {  // <form method="dialog">: any button closes
#if !defined(LVGL_MOCK_ENABLED)
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); ++i) {
        lv_obj_t* c = lv_obj_get_child(o, i);
        if (lv_obj_check_type(c, &lv_button_class)) lv_obj_add_event_cb(c, onDialogClose, LV_EVENT_CLICKED, back);
        closeButtons(c, back);
    }
#else
    (void)o;
    (void)back;
#endif
}

[[gnu::noinline]] void dialogElement(const TagRef& t, lv_obj_t* box, const LayoutContext& ctx) {
    lv_obj_t* host = hostOf(box);
    lv_obj_t* back = plainObj(host);
    lv_obj_set_size(back, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(back, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(back, LV_OPA_50, LV_PART_MAIN);
    lv_obj_set_flex_flow(back, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(back, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_flag(back, LV_OBJ_FLAG_CLICKABLE);  // modal: taps stay in the dialog
    lv_obj_t* win = newBox(back);
    lv_obj_set_width(win, lv_pct(80));
    lv_obj_set_style_bg_color(win, lv_color_hex(kPanel), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(win, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(win, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(win, 16, LV_PART_MAIN);
    lv_obj_set_style_text_font(win, Font::get(UI::Font::SMALL), LV_PART_MAIN);
    lv_obj_set_style_text_color(win, lv_color_hex(kText), LV_PART_MAIN);
    renderInto(t, win, ctx);
    const P::String body(t.cstart, t.cend - t.cstart);
    if (body.find("method=\"dialog\"") != P::String::npos) closeButtons(win, back);
    if (!has(t, "open")) lv_obj_add_flag(back, LV_OBJ_FLAG_HIDDEN);
    applyGlobal(t, back);
    boxes.setContent(back, win);
    lv_obj_move_foreground(back);
}

// ---- Embedded content: fallback or placeholder ----

void placeholder(const TagRef& t, lv_obj_t* box) {
    lv_obj_t* p = plainObj(box);
    P::String w = attr(t, "width");
    lv_obj_set_width(p, w.empty() ? lv_pct(100) : parse_size(w.c_str()));
    lv_obj_set_height(p, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(p, lv_color_hex(kPanel), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(p, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(p, lv_color_hex(kRule), LV_PART_MAIN);
    lv_obj_set_style_radius(p, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_all(p, 8, LV_PART_MAIN);
    P::String h = attr(t, "height");
    if (!h.empty()) lv_obj_set_height(p, parse_size(h.c_str()));
    P::String text = P::String("[") + t.name.c_str() + "]";
    P::String title = attr(t, "title");
    if (title.empty()) title = attr(t, "alt");
    if (!title.empty()) text += " " + title;
    lv_obj_t* l = newTextLabel(p, text.c_str());
    lv_label_set_long_mode(l, LV_LABEL_LONG_CLIP);  // the box keeps the author's size
    lv_obj_set_style_text_color(l, lv_color_hex(kDim), LV_PART_MAIN);
    applyGlobal(t, p);
}

[[gnu::noinline]] void fallbackElement(const TagRef& t, lv_obj_t* box, const LayoutContext& ctx) {
    if (is(t.name, "svg") && t.cstart && t.cend > t.cstart) {
        const std::string_view content(t.cstart, size_t(t.cend - t.cstart));
        int32_t width = 0;
        for (const auto& d : textDecls(t)) {
            const bool responsive = d.name == "width" && d.value.find('%') != P::String::npos;
            int32_t px = 0;
            const bool valid = responsive && imageLength(d.value, imageBasis(box), px) && px > 0 && px <= 4096;
            if (valid)
                width = px;
        }
        auto* image = UI::Svg::create(box, rawAttrs(t), content, width);
        if (image) {
            applyGlobal(t, image);
            return;
        }
    } else if (!is(t.name, "math") && !is(t.name, "svg")) {
        // fallback content = what a browser without the feature shows (sources/tracks excluded)
        Seg probe(nullptr, ctx);
        {
            UI::Dom::Pause dry;  // its elements are recorded when it is built, below
            walk(t.cstart, t.cend, probe, plainStyle(), true);
        }
        bool text = false;
        for (const auto& it : probe.items()) {
            for (char c : it.text) text = text || !isspace(static_cast<unsigned char>(c));
        }
        if (text) {
            lv_obj_t* b = newBox(box);
            applyGlobal(t, b);
            renderInto(t, b, ctx);
            return;
        }
    }
    placeholder(t, box);
}

// ---- Table cells TelaOS does not know ----

// Whether a rule of the page or style="" gives t a font weight
bool cssSetsWeight(const TagRef& t) {
    UI::CssElement el;
    el.tag = t.name;
    el.attrs = rawAttrs(t);
    UI::Css::findAttr(el.attrs, "id", el.id);
    UI::Css::findAttr(el.attrs, "class", el.classes);
    for (const UI::CssDecl& d : UI::Css::instance().cascade(el, attr(t, "style"))) {
        if (d.name == "font-weight" || d.name == "font") return true;
    }
    return false;
}

void thElement(const TagRef& t, lv_obj_t* parent) {
    // same as TelaOS <td>, header look: bold (unless the page gives a weight) and centered
    P::String s = "<td";
    s.append(t.astart, t.aend - t.astart);
    s += ">";
    s.append(t.cstart, t.cend - t.cstart);
    s += "</td>";
    {
        UI::Dom::As as(t.name, rawAttrs(t));
        parse_children(s.c_str(), static_cast<int>(s.size()), parent);
    }
    if (lv_obj_t* td = lv_obj_get_child(parent, -1)) {
        if (!cssSetsWeight(t)) {
            const lv_font_t* f = lv_obj_get_style_text_font(td, LV_PART_MAIN);
            setFace(td, UI::Font::get(UI::Font::sizeOf(f), true, UI::Font::isItalic(f), UI::Font::familyOf(f)));
        }
        lv_obj_set_style_text_align(td, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    }
}

// ============ Dispatch ============

[[gnu::noinline]] void pictureElement(const TagRef& t, lv_obj_t* box) {
    TagRef img;
    if (findChild(t, "img", img)) {
        const std::string_view body(t.cstart, static_cast<size_t>(t.cend - t.cstart));
        imgElement(img, box, UI::WebView::pictureSource(body));
    }
}

// Render the contents once. An image is already a box, a text link
// gets a content-sized label so CSS sizes and backgrounds apply to it.
[[gnu::noinline]] void linkAtom(const TagRef& t, const Style& s, lv_obj_t* parent, const LayoutContext& ctx) {
    Seg inner(parent, ctx);
    {
        Inside in(t);
        walk(t.cstart, t.cend, inner, s, true);
    }
    auto& parts = inner.items();
    if (!parts.empty() && parts[0].type == Seg::Item::ATOM) {
        const auto& child = parts[0].atom;
        if (is(child.name, "img") || is(child.name, "picture")) {
            const auto before = lv_obj_get_child_count(parent);
            Inside in(t);
            renderAtom(child, parent);
            if (before < lv_obj_get_child_count(parent))
                makeClickable(lv_obj_get_child(parent, -1), s.href, s.onclick);
            const auto& ancestors = UI::CssScope::ancestors();
            if (!ancestors.empty()) {
                auto* overlay = UI::Css::instance().linkOverlay(parent, ancestors.back());
                if (overlay)
                    makeClickable(overlay, s.href, s.onclick);
            }
            return;
        }
    }
    P::String text;
    for (const auto& part : parts)
        text += part.text;
    while (!text.empty() && text.back() == ' ')
        text.pop_back();
    auto* label = lv_label_create(parent);
    lv_label_set_text(label, text.c_str());
    if (s.color != kInherit)
        lv_obj_set_style_text_color(label, lv_color_hex(s.color), 0);
    applyGlobal(t, label);
    if (lv_obj_has_flag(label, LV_OBJ_FLAG_IGNORE_LAYOUT))
        lv_obj_add_flag(label, LV_OBJ_FLAG_FLOATING);
    makeClickable(label, s.href, s.onclick);
}

void renderAtom(const TagRef& t, lv_obj_t* parent) {
    const char* n = t.name.c_str();
    BrowserSized sized;
    const bool svgLabel = is(n, "label") && g_core.app().isHtmlDocument() && isImageOnly(t, "svg");
    if (is(n, "img"))
        imgElement(t, parent);
    else if (is(n, "picture"))
        pictureElement(t, parent);
    else if (is(n, "input") && isHtmlInput(t.astart, t.aend)) inputElement(t, parent);
    else if (is(n, "textarea")) textareaElement(t, parent);
    else if (is(n, "progress")) barElement(t, parent, false);
    else if (is(n, "meter")) barElement(t, parent, true);
    else if (svgLabel) {
        auto* box = plainObj(parent);
        lv_obj_set_size(box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        applyGlobal(t, box);
        renderInto(t, box, LayoutContext{});
    } else
        delegate(t, parent);
}

// The cases of renderBlock with a segment or a tag of their own: functions of their own, so that
// renderBlock, which every block of a page goes through, has none of them in its frame
[[gnu::noinline]] void inlineAlone(const TagRef& t, const TagInfo* ti, lv_obj_t* box, const LayoutContext& ctx) {
    Seg seg(box, ctx);
    inlineTag(t, ti, seg, plainStyle());
    seg.flush();
}

[[gnu::noinline]] void atomAlone(const TagRef& t, lv_obj_t* box, const LayoutContext& ctx) {
    Seg seg(box, ctx);
    seg.atom(t);
    seg.flush();
}

void renderBlock(const TagRef& t, lv_obj_t* box, const LayoutContext& ctx) {
    const char* n = t.name.c_str();
    const TagInfo* ti = info(n);
    if (!ti) {  // TelaOS tag inside HTML content
        delegate(t, box);
        return;
    }
    switch (ti->kind) {
        case Kind::Block: blockElement(t, box, ctx); return;
        case Kind::Text: textElement(t, box, ctx); return;
        case Kind::List: listElement(t, box, ctx); return;
        case Kind::Item: listItem(t, box, ctx, "\xE2\x80\xA2"); return;
        case Kind::Fallback: fallbackElement(t, box, ctx); return;
        case Kind::Hidden:
            if (is(n, "link"))
                linkTag(t);
            return;
        case Kind::Inline:
            inlineAlone(t, ti, box, ctx);
            return;
        case Kind::Special: break;
    }
    if (is(n, "hr")) hrElement(t, box);
    else if (is(n, "img") || is(n, "input") || is(n, "textarea") || is(n, "progress") || is(n, "meter")) {
        atomAlone(t, box, ctx);
    } else if (is(n, "pre") || is(n, "xmp") || is(n, "listing") || is(n, "plaintext")) preElement(t, box, ctx);
    else if (is(n, "details")) detailsElement(t, box, ctx);
    else if (is(n, "dialog")) dialogElement(t, box, ctx);
    else if (is(n, "marquee")) marqueeElement(t, box);
    else if (is(n, "picture")) {
        atomAlone(t, box, ctx);
    } else if (is(n, "html")) {
        applyDir(box, attr(t, "dir").c_str());  // <html dir="rtl">: the whole document
        renderInto(t, box, ctx);
    }
    else if (is(n, "th")) textElement(t, box, ctx);  // outside a table row: plain text
    else if (is(n, "thead") || is(n, "tbody") || is(n, "tfoot")) {
        parse_children(t.cstart, static_cast<int>(t.cend - t.cstart), box);
    } else if (is(n, "style")) parseStyleTag(t);
    else if (is(n, "br")) {
        lv_obj_t* sp = plainObj(box);
        lv_obj_set_size(sp, lv_pct(100), 8);
    }
}

}  // namespace

#ifndef LVGL_MOCK_ENABLED
bool isLineAdjustment(lv_obj_t* object, lv_style_prop_t property) {
    if (property == LV_STYLE_PAD_TOP)
        return lineLayout.hasState(object) && lineLayout.state(object).padded;
    const bool margin = property == LV_STYLE_MARGIN_TOP || property == LV_STYLE_MARGIN_BOTTOM;
    if (!margin)
        return false;
    auto* row = lv_obj_get_parent(object);
    if (!row || !lineLayout.hasState(row))
        return false;
    for (const auto& item : lineLayout.state(row).items) {
        if (item.obj == object)
            return true;
    }
    return false;
}
#endif

// ============ Public API ============

bool handles(const char* tag) { return tag && info(tag) != nullptr; }

bool isTextBlock(std::string_view tag) {
    const auto* meta = info(tag);
    return meta && (meta->kind == Kind::Text || meta->kind == Kind::Item);
}

bool isVoid(const char* tag) { return tag && isVoidName(tag); }

bool isNestable(const char* tag) { return handles(tag) && !isVoidName(tag) && !rawText(tag); }

bool isHtmlInput(const char* astart, const char* aend) {
    return g_core.app().isHtmlDocument() || !getAttr(astart, aend, "type").empty();
}

bool isHtmlTable(std::string_view attrs) {
    const UI::Attrs a(attrs);
    return !a.has("x") && !a.has("y") && !a.has("w") && !a.has("h");
}

void setTextColor(lv_obj_t* host, uint32_t rgb, uint8_t opa) {
    auto* root = boxes.rootOf(host);
    if (!root)
        return;
    lv_obj_set_style_text_color(root, lv_color_hex(rgb), LV_PART_MAIN);
    if (opa < LV_OPA_COVER)
        lv_obj_set_style_text_opa(root, opa, LV_PART_MAIN);
}

bool linksStylesheet(std::string_view rel) {
    return stylesheetTokens(rel);
}

void linkStylesheet(std::string_view rel, std::string_view href, std::string_view media, bool disabled) {
    if (disabled || href.empty() || !linksStylesheet(rel))
        return;
    if (!media.empty() && !UI::cssMediaMatches(media)) {  // another screen's
        LOG_D(Log::UI, "<link>: %.*s is for media %.*s", static_cast<int>(href.size()), href.data(),
              static_cast<int>(media.size()), media.data());
        return;
    }
    if (UI::WebView::remote()) {
        if (auto* css = UI::WebView::stylesheet(href))
            UI::Css::instance().parse(*css);
        return;
    }
    const bool remote = href.find("://") != std::string_view::npos || href.substr(0, 2) == "//";
    if (remote) {
        LOG_W(Log::UI, "<link>: %.*s is not a file of the watch, left out", static_cast<int>(href.size()),
              href.data());
        return;
    }
    const P::String path = resolve_resource_path(P::String(href));
    if (path.empty())
        return;
    if (!LittleFS.exists(path.c_str())) {  // a browser leaves out a stylesheet that does not load
        LOG_W(Log::UI, "<link>: no file %s, left out", path.c_str());
        return;
    }
    File f = LittleFS.open(path.c_str(), "r");
    P::String css(f.size(), '\0');
    css.resize(f.readBytes(&css[0], css.size()));
    f.close();
    UI::Css::instance().parse(css);
    LOG_I(Log::UI, "<link>: %s, %d bytes", path.c_str(), static_cast<int>(css.size()));
}

namespace {

#if TELA_SUPPORT_JS
bool classicScript(std::string_view attrs) {
    std::string_view value;
    const bool typed = UI::Css::findAttr(attrs, "type", value);
    if (!typed)
        UI::Css::findAttr(attrs, "language", value);
    auto kind = UI::Css::trim(value);
    for (auto& ch : kind) {
        if (ch >= 'A' && ch <= 'Z')
            ch += 'a' - 'A';
    }
    if (kind.empty())
        return true;
    if (!typed)
        return kind == "javascript" || kind == "ecmascript";
    return kind == "text/javascript" || kind == "application/javascript" ||
           kind == "text/ecmascript" || kind == "application/ecmascript";
}

void collectScript(std::string_view attrs, std::string_view source) {
    if (!classicScript(attrs))
        return;
    auto& scripts = g_core.app().documentScripts;
    constexpr size_t kMaxSource = 256 * 1024;
    size_t available = kMaxSource;
    for (const auto& script : scripts)
        available -= script.size();
    if (scripts.size() >= 32 || !available)
        return;
    std::string_view url;
    if (UI::Css::findAttr(attrs, "src", url)) {
        if (UI::WebView::remote()) {
            const auto* code = UI::WebView::script(url);
            const bool fits = code && !code->empty() && code->size() <= available;
            if (fits && code->find('\0') == code->npos)
                scripts.push_back(*code);
            return;
        }
        const auto path = resolve_resource_path(P::String(url));
        if (path.empty() || !LittleFS.exists(path.c_str()))
            return;
        File file = LittleFS.open(path.c_str(), "r");
        if (!file || file.size() > available)
            return;
        P::String code(file.size(), '\0');
        code.resize(file.readBytes(code.data(), code.size()));
        scripts.push_back(std::move(code));
    } else if (!source.empty() && source.size() <= available) {
        scripts.emplace_back(source);
    }
}
#endif

// HTML attribute names are case insensitive. Preserve values (including case
// in filenames) and keep application event handlers and bindings out of HTML.
void documentAttrs(P::String& out, std::string_view attrs) {
    const UI::Attrs attributes(attrs);
    size_t pos = 0;
    std::string_view name, value;
    while (attributes.next(pos, name, value)) {
        const auto key = lower(P::String(name));
        if (key == "bind")
            continue;
        if (key.compare(0, 2, "on") == 0) {
#if TELA_SUPPORT_JS
            // Keep JS handlers away from the widget builders' Lua callbacks.
            static constexpr const char* events[] = {
                "onclick", "oninput", "onchange", "onfocus", "onblur", "onload", "onsubmit"
            };
            if (!oneOf(key, events) || value.empty())
                continue;
            if (!g_core.app().scriptsAllowed)
                continue;
            g_core.app().documentHandlers = true;
            out += " data-tela-js-";
            out += key;
#else
            continue;
#endif
        } else {
            if (key.compare(0, 13, "data-tela-js-") == 0)
                continue;  // never turn a page's own data attributes into code
            out += ' ';
            out += key;
        }
        if (value.data()) {
            const char* after = name.data() + name.size();
            out.append(after, attrs.data() + pos - after);
        }
    }
}

// Make a single pass over the document before layout. Styles in the head
// apply to the body, even when html/head/body tags or their end tags are omitted.
struct Document {
    P::String htmlAttrs, bodyAttrs, content;
    bool doctype = false;
    LessThan mode = LessThan::TagsOnly;
};

// Do not dispatch non-HTML elements to the application's widget builders.
bool documentWrapper(std::string_view name) {
    static constexpr const char* wrappers[] = {"head", "html", "body", "meta", "base", "switch", "slider",
                                               "image", "markdown", "webview", "qr", "tabs", "tab", "list", "item",
                                               "page", "group", "app", "ui", "state"};
    for (const char* wrapper : wrappers) {
        if (sameNoCase(name, wrapper))
            return true;
    }
    return false;
}

[[gnu::noinline]] void readDocument(std::string_view text, Document& doc) {
    if (text.substr(0, 3) == "\xEF\xBB\xBF")
        text.remove_prefix(3);
    const char* p = text.data();
    const char* end = p + text.size();
    doc.content.reserve(text.size());
    while (p < end) {
        if (*p != '<') {
            const auto* lt = static_cast<const char*>(memchr(p, '<', end - p));
            const auto* stop = lt ? lt : end;
            doc.content.append(p, stop - p);
            p = stop;
            continue;
        }
        if (commentAt(p, end)) {
            p = skipMarkup(p, end);
            continue;
        }
        const bool special = end - p > 1 && (p[1] == '/' || p[1] == '!' || p[1] == '?');
        if (special) {
            size_t pos = 0;
            const auto token = nextMarkup({p, static_cast<size_t>(end - p)}, pos);
            if (token.kind == Markup::End)
                break;
            const bool doctype = pos > 9 && sameNoCase(token.name, "!doctype");
            if (doctype && isspace(static_cast<unsigned char>(p[9])))
                doc.doctype = true;
            if (token.kind == Markup::Close && !documentWrapper(token.name)) {
                if (memchr(p + 1, '<', pos - 1))
                    doc.mode = LessThan::Source;
                doc.content.append(p, pos);
            }
            p += pos;
            continue;
        }
        TagRef t;
        if (!readStart(p, end, t)) {
            doc.content += "&lt;";
            ++p;
            continue;
        }
        p = t.next;
        const auto name = std::string_view(t.name);
        if (name == "template" || name == "noscript") {
            const auto* start = t.next;
            readTag(t.src, end, t);
            p = t.next == start ? end : t.next;
            continue;
        }
        if (name == "html" || name == "body") {
            documentAttrs(name == "html" ? doc.htmlAttrs : doc.bodyAttrs, rawAttrs(t));
            continue;
        }
        if (documentWrapper(name))
            continue;
        if (name == "link") {
            P::String attrs;
            documentAttrs(attrs, rawAttrs(t));
            t.astart = attrs.c_str();
            t.aend = t.astart + attrs.size();
            linkTag(t);
            continue;
        }
        const bool raw = rawText(name);
        if (raw) {
            size_t after;
            const auto close = closingTag({p, static_cast<size_t>(end - p)}, 0, name, false, &after);
            t.cend = close == std::string_view::npos ? end : p + close;
            p += after;
            if (name == "style")
                parseStyleTag(t);
            if (name == "title" && g_core.app().documentTitle.empty()) {
                const size_t size = std::min<size_t>(256, t.cend - t.cstart);
                g_core.app().documentTitle = UI::StringUtils::decodeEntities(
                    P::String(t.cstart, size), UI::StringUtils::EntityContext::Text);
            }
#if TELA_SUPPORT_JS
            if (name == "script" && g_core.app().scriptsAllowed)
                collectScript(rawAttrs(t), {t.cstart, static_cast<size_t>(t.cend - t.cstart)});
#endif
            if (name == "script" || name == "title" || name == "style")
                continue;
        }
        // A raw body or a literal '<' inside a tag needs the full scanner.
        // Check while copying the tag, without a second pass or a token index.
        if (raw || memchr(t.src + 1, '<', t.aend - t.src - 1))
            doc.mode = LessThan::Source;
        doc.content += '<';
        doc.content += t.name.c_str();
        documentAttrs(doc.content, rawAttrs(t));
        doc.content += '>';
        if (raw)
            doc.content.append(t.cstart, p - t.cstart);
    }
}

}  // namespace

void renderFragment(std::string_view source, lv_obj_t* box) {
    // The same HTML filter as a full document. No scripts or native callbacks
    // are installed from strings passed to insertAdjacentHTML.
    auto& app = g_core.app();
    const bool scripts = app.scriptsAllowed;
    app.scriptsAllowed = false;
    Document doc;
    readDocument(source, doc);
    app.scriptsAllowed = scripts;
    if (doc.content.empty())
        return;
    const auto* start = doc.content.c_str();
    LayoutContext ctx{};
    Seg seg(box, ctx);
    walk(start, start + doc.content.size(), seg, plainStyle(), false);
    seg.flush();
    collapse(box);
}

// The page scrolls over its direct child, html. LVGL otherwise loses
// visible content past a constrained html or body, including a percentage
// height resolved against an auto-sized parent. Leave intentional clips
// and nested scroll areas alone.
static void fitDocumentBox(lv_obj_t* box) {
#ifndef LVGL_MOCK_ENABLED
    if (!lv_obj_has_flag(box, LV_OBJ_FLAG_OVERFLOW_VISIBLE))
        return;
    const auto height = lv_obj_get_style_height(box, 0);
    const auto limit = lv_obj_get_style_max_height(box, 0);
    if (height == LV_SIZE_CONTENT && limit == LV_COORD_MAX)
        return;
    lv_obj_update_layout(box);
    if (lv_obj_get_scroll_bottom(box) <= 0)
        return;
    // Keep at least the requested height while allowing the document
    // to grow to the last in-flow child.
    if (height != LV_SIZE_CONTENT) {
        lv_obj_set_style_min_height(box, lv_obj_get_height(box), 0);
        lv_obj_set_height(box, LV_SIZE_CONTENT);
    }
    if (limit != LV_COORD_MAX)
        lv_obj_set_style_max_height(box, LV_COORD_MAX, 0);
#else
    (void)box;
#endif
}

#ifndef LVGL_MOCK_ENABLED
// An absolutely positioned child can be translated past the end of body.
// Keep it out of flow, but include that tail in the document scroll range.
static void documentPaintRoom(lv_event_t* e) {
    lv_event_set_ext_draw_size(e, static_cast<int32_t>(reinterpret_cast<intptr_t>(lv_event_get_user_data(e))));
}

static void includeDocumentTail(lv_obj_t* root, lv_obj_t* body) {
    const bool visible = lv_obj_has_flag(body, LV_OBJ_FLAG_OVERFLOW_VISIBLE) &&
                         lv_obj_has_flag(root, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
    if (!visible)
        return;
    lv_obj_update_layout(root);
    lv_area_t box, outer;
    lv_obj_get_coords(body, &box);
    lv_obj_get_coords(root, &outer);
    auto bottom = box.y2;
    const auto count = lv_obj_get_child_count(body);
    for (uint32_t i = 0; i < count; ++i) {
        auto* child = lv_obj_get_child(body, i);
        const bool absolute = lv_obj_has_flag(child, LV_OBJ_FLAG_IGNORE_LAYOUT);
        if (!absolute || lv_obj_has_flag(child, LV_OBJ_FLAG_HIDDEN))
            continue;
        lv_area_t rect;
        lv_obj_get_coords(child, &rect);
        bottom = std::max(bottom, rect.y2);
    }
    if (bottom <= box.y2)
        return;
    for (auto* item : {body, root}) {
        const intptr_t extra = bottom - (item == root ? outer.y2 : box.y2);
        if (extra <= 0)
            continue;
        lv_obj_add_event_cb(item, documentPaintRoom, LV_EVENT_REFR_EXT_DRAW_SIZE, reinterpret_cast<void*>(extra));
        lv_obj_refresh_ext_draw_size(item);
    }
    const auto margin = lv_obj_get_style_margin_bottom(root, 0);
    if (bottom > outer.y2 + margin)
        lv_obj_set_style_margin_bottom(root, bottom - outer.y2, 0);
}
#endif

void renderDocument(const char* source, lv_obj_t* page, bool glyphFallback) {
    // Keep the document's many small LVGL objects off the internal heap.
    MemoryManager::InPsram documentMemory;
    Document doc;
    readDocument(source, doc);
    const auto canvas = UI::Css::instance().canvas(doc.htmlAttrs, doc.bodyAttrs);
    const uint32_t bg = canvas.hasBackground && canvas.backgroundOpa ? canvas.background : 0xffffff;
    lv_obj_set_style_bg_color(page, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(page, 0, 0);
    lv_obj_add_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(page, LV_DIR_VER);

    lv_obj_t* root = newBox(page);
    const auto* serif = UI::Font::get(UI::Font::SMALL, false, false, UI::FontFamily::Serif);
    lv_obj_set_style_text_font(root, UI::Font::withSubstitutions(serif, glyphFallback), 0);
    lv_obj_set_style_text_color(root, lv_color_hex(canvas.hasColor ? canvas.color : 0), 0);
    const auto tag = [&](const char* name, const P::String& attrs) {
        return refFrom(name, attrs.c_str(), attrs.c_str() + attrs.size(), doc.content.c_str());
    };
    const auto html = tag("html", doc.htmlAttrs);
    applyGlobal(html, root);
    Inside in(html);
    lv_obj_t* body = newBox(root);
    lv_obj_set_style_margin_top(body, kBodyPad, 0);
    lv_obj_set_style_margin_bottom(body, kBodyPad, 0);
    lv_obj_set_style_margin_left(body, kBodyPad, 0);
    lv_obj_set_style_margin_right(body, kBodyPad, 0);
    const auto content = tag("body", doc.bodyAttrs);
    applyGlobal(content, body);
    boxes.margins(body).quirksBody = !doc.doctype;
    renderInto(content, body, LayoutContext{false, doc.mode});
    noteObj(root, body, 0, 0);
    collapse(root);
    fitDocumentBox(body);
    fitDocumentBox(root);
#ifndef LVGL_MOCK_ENABLED
    includeDocumentTail(root, body);
#endif
}

void create(const char* tag, const char* astart, const char* aend, const char* content, lv_obj_t* parent) {
    TagRef t = refFrom(tag, astart, aend, content);
    // Table context: these live inside TelaOS table/tr containers, not in a flow box
    if (is(tag, "thead") || is(tag, "tbody") || is(tag, "tfoot")) {
        parse_children(t.cstart, static_cast<int>(t.cend - t.cstart), parent);
        return;
    }
    if (is(tag, "th") && !boxes.contains(parent)) {  // in a TelaOS <tr>
        thElement(t, parent);
        return;
    }
    if (is(tag, "caption")) {
        textElement(t, parent, LayoutContext{});
        return;
    }
    if (is(tag, "link")) {
        linkTag(t);
        return;
    }
    const TagInfo* ti = info(tag);
    if (!ti || ti->kind == Kind::Hidden) return;
    if (is(tag, "style")) {
        parseStyleTag(t);
        return;
    }
    lv_obj_t* box = flowParent(parent);
    Seg seg(box, defaultContext);
    handleTag(t, seg, plainStyle(), false);
    seg.flush();
    collapseOut(box);  // the page's elements come one by one; or a script's, into a block
    LOG_D(Log::UI, "html: <%s>", tag);
}

namespace {

// Inline-level start tag at p: text formatting, <br>, HTML form controls and images.
// TelaOS widgets (label, button, input without type=) are not: they keep their own placement.
bool inlineLevelAt(const char* p, const char* end, TagRef& t) {
    if (!readStart(p, end, t))
        return false;
    const auto& name = t.name;
    const TagInfo* ti = info(name);
    const bool unknown = !ti && !isTelaTag(name);  // <my-widget>, <blink>: inline, content shown
    const bool candidate = (ti && ti->kind == Kind::Inline) || unknown || is(name, "br") || is(name, "wbr") ||
                           is(name, "img") || is(name, "picture") || is(name, "textarea") || is(name, "progress") ||
                           is(name, "meter") || is(name, "input");
    if (!candidate)
        return false;
    finishTag(end, t);
    return !is(name, "input") || isHtmlInput(t.astart, t.aend);
}

// End of the run of text and inline-level elements starting at p; any = it has content
const char* runEnd(const char* p, const char* end, bool& any) {
    any = false;
    while (p < end) {
        if (*p != '<') {
            if (!isspace(static_cast<unsigned char>(*p))) any = true;
            ++p;
            continue;
        }
        if (commentAt(p, end)) {
            p = skipMarkup(p, end);
            continue;
        }
        if (p + 1 < end && (p[1] == '/' || p[1] == '!' || p[1] == '?')) return p;
        if (p + 1 >= end || !isalpha(static_cast<unsigned char>(p[1]))) {  // a lone '<' is text
            any = true;
            ++p;
            continue;
        }
        TagRef t;
        if (!inlineLevelAt(p, end, t)) return p;
        any = true;
        p = t.next;
    }
    return end;
}

}  // namespace

bool hasFlowContent(const char* html, size_t len) {
    const char* p = html;
    const char* end = html + len;
    while (p < end) {
        if (*p == '<') {
            if (commentAt(p, end)) {
                p = skipMarkup(p, end);
                continue;
            }
            TagRef t;
            if (readTag(p, end, t)) {
                const TagInfo* ti = info(t.name);
                if ((ti && ti->kind == Kind::Inline) || is(t.name, "br")) return true;  // <b>, <a>, <br>
                p = t.next;
                continue;
            }
            p = skipMarkup(p, end);
            continue;
        }
        if (!isspace(static_cast<unsigned char>(*p))) return true;
        ++p;
    }
    return false;
}

bool hasOptionalEnd(const char* tag) { return tag && optionalEnd(tag); }

const char* impliedEnd(const char* tag, const char* content, const char* end) {
    return impliedClose(content, end, tag);
}

bool hasHtml(const char* html, size_t len) {
    const char* p = html;
    const char* end = html + len;
    while (p < end) {
        if (*p != '<') {
            if (!isspace(static_cast<unsigned char>(*p))) return true;  // direct text
            ++p;
            continue;
        }
        if (commentAt(p, end)) {
            p = skipMarkup(p, end);
            continue;
        }
        TagRef t;
        if (!readStart(p, end, t)) {
            p = skipMarkup(p, end);
            continue;
        }
        const auto& name = t.name;
        // a standard HTML element that renders; table parts (<th>, <thead>) stay inside the TelaOS
        // table, <style> and hidden elements render nothing
        const TagInfo* ti = info(name);
        const bool tablePart = is(name, "caption") || is(name, "thead") || is(name, "tbody") ||
                               is(name, "tfoot") || is(name, "th");
        if (ti && ti->kind != Kind::Hidden && !tablePart && !is(name, "style") && !is(name, "input")) return true;
        finishTag(end, t);
        if (is(name, "input") && isHtmlInput(t.astart, t.aend)) return true;
        if (is(name, "table") && isHtmlTable(rawAttrs(t)))
            return true;
        p = t.next;
    }
    return false;
}

bool isPositioned(const char* tag, const char* astart, const char* aend) {
    if (!getAttr(astart, aend, "x").empty() || !getAttr(astart, aend, "y").empty()) return true;
    // a container's align= is flex alignment of its children, not its own position
    const bool container = is(tag, "div") || is(tag, "table") || is(tag, "tr") || is(tag, "td");
    return !container && (!getAttr(astart, aend, "align").empty() || !getAttr(astart, aend, "valign").empty());
}

lv_obj_t* flowBox(lv_obj_t* parent) { return flowParent(parent); }

bool inFlow(lv_obj_t* box) { return boxes.contains(box); }

bool browserSized() { return BrowserSized::active(); }

bool setText(lv_obj_t* obj, const char* text) {
    if (!obj) return false;
    const char* s = text ? text : "";
    lv_obj_t* const owner = obj;
    obj = boxes.contentOf(obj);
#if LV_USE_SPAN
    if (lv_obj_check_type(obj, &lv_spangroup_class)) {  // formatted paragraph: one plain span
        UI::Dom::contentReplaced(owner);  // its <b>, <a>... are gone
        while (lv_spangroup_get_span_count(obj) > 0) lv_spangroup_delete_span(obj, lv_spangroup_get_child(obj, 0));
        lv_span_set_text(lv_spangroup_new_span(obj), s);
        refreshSpans(obj);
        return true;
    }
#endif
    if (forms.toggle(obj)) {
        lv_checkbox_set_text(obj, s);
        return true;
    }
    if (boxes.contains(obj)) {  // a block: the text replaces its content, like DOM textContent
        UI::Dom::contentReplaced(owner);
        g_core.app().forgetInside(obj);  // {var} and ui.* no longer reach what is deleted here
        lv_obj_clean(obj);
        noteObj(obj, newTextLabel(obj, s), 0, 0, 0, true);
        return true;
    }
    return false;
}

lv_obj_t* contentOf(lv_obj_t* obj) {
    return boxes.contentOf(obj);
}

void marginsAside(lv_obj_t* obj) {
    lv_obj_t* const box = obj ? lv_obj_get_parent(obj) : nullptr;
    if (!box || !boxes.contains(box))
        return;
#ifndef LVGL_MOCK_ENABLED
    auto& kids = boxes.margins(box).kids;
    const auto it = kids.find(obj);
    if (it != kids.end() && it->second.text) {
        Margin& m = it->second;
        setLeading(obj, m, 0);
        if (m.adjustedSpace) {
            lv_obj_remove_local_style_prop(obj, LV_STYLE_TEXT_LINE_SPACE, LV_PART_MAIN);
            m.adjustedSpace = false;
        }
    }
#endif
    for (int side : {kAbove, kBelow}) lv_obj_remove_local_style_prop(obj, kMarginProp[side], LV_PART_MAIN);
}

void tableDefaults(lv_obj_t* table) {
    // In quirks mode the table starts with normal line height. CSS on
    // the table itself is applied afterwards.
    if (quirksMode(table)) {
        UI::setLineHeightRule(table, 0);
        lv_obj_set_style_text_line_space(table, 0, 0);
    }
}

int flowRemainder(const lv_obj_t* box) {
    const auto it = boxes.findMargins(box);
    return it ? it->remainder : 0;
}

int tableBreaks(lv_obj_t* host, std::string_view content) {
    // HTML foster parenting: a break between cells belongs before the
    // table. Skip complete cells, including nested tables and their breaks.
    UI::TagReader reader(content);
    UI::StartTag tag;
    int count = 0;
    while (!reader.done()) {
        if (reader.next(tag) != UI::TagReader::Step::Tag)
            continue;
        if (tag.id == UI::TagId::Tr) {
            UI::TagReader row(reader.content(tag));
            UI::StartTag child;
            while (!row.done()) {
                if (row.next(child) != UI::TagReader::Step::Tag)
                    continue;
                if (child.name == "br")
                    ++count;
                else
                    row.content(child);
            }
        } else {
            const bool section = tag.name == "tbody" || tag.name == "thead" || tag.name == "tfoot";
            if (!section)
                reader.content(tag);
        }
    }
    if (!count)
        return 0;
    auto* space = plainObj(host);
    const int line = lv_font_get_line_height(lv_obj_get_style_text_font(host, 0)) + UI::cssLeading(host);
    const int64_t advance = int64_t(line) * UI::kLineUnits + UI::lineRemainder(host);
    const int64_t units = std::min<int64_t>(INT16_MAX * UI::kLineUnits, count * advance);
    const int px = (units + UI::kLineUnits / 2) / UI::kLineUnits;
    lv_obj_set_size(space, lv_pct(100), px);
    noteObj(host, space, 0, 0, 0, true);
    return int(units) - px * UI::kLineUnits;
}

void spaceTableRows(lv_obj_t* table) {
    lv_obj_t* parent = lv_obj_get_parent(table);
    if (inFlow(parent))
        noteObj(parent, table, 0, 0);
    // The column layout already adds one vertical gap between successive rows.
    // Margins add the outer gaps without overwriting the table's own CSS padding.
    const int32_t x = lv_obj_get_style_pad_column(table, LV_PART_MAIN);
    const int32_t y = lv_obj_get_style_pad_row(table, LV_PART_MAIN);
    const int32_t count = lv_obj_get_child_count(table);
    for (int32_t i = 0; i < count; ++i) {
        lv_obj_t* row = lv_obj_get_child(table, i);
        const bool flex = lv_obj_get_style_layout(row, LV_PART_MAIN) == LV_LAYOUT_FLEX;
        if (!flex)
            continue;  // caption
        lv_obj_set_style_pad_column(row, x, LV_PART_MAIN);
        lv_obj_set_style_margin_left(row, x, LV_PART_MAIN);
        lv_obj_set_style_margin_right(row, x, LV_PART_MAIN);
        lv_obj_set_style_margin_top(row, i == 0 ? y : 0, LV_PART_MAIN);
        lv_obj_set_style_margin_bottom(row, i + 1 == count ? y : 0, LV_PART_MAIN);
    }
}

void restyled(lv_obj_t* obj, const char* tag, std::string_view attrs) {
    lv_obj_t* const box = obj ? lv_obj_get_parent(obj) : nullptr;
    if (!box || !boxes.contains(box))
        return;
    if (tag && is(tag, "table") && isHtmlTable(attrs))
        spaceTableRows(obj);
    const auto r = boxes.margins(box).kids.emplace(obj, Margin{});
    Margin& m = r.first->second;
    if (r.second) {  // it came here from another box: a browser's margins for its tag
        m.ua[kAbove] = m.ua[kBelow] = uaMargin(tag ? tag : "", listDepthOf(box) > 0);
        const auto name = tag ? tag : "";
        m.keep = !info(name) && !htmlDiv(name) && !boxes.contains(obj);
    }
    ownMargins(obj, m);
    lv_obj_mark_layout_as_dirty(box);  // flex lays the box out again, and its margins are worked out
}

P::String getText(lv_obj_t* obj) {
    if (!obj || UI::WebView::isFrame(obj))
        return {};
    obj = boxes.contentOf(obj);
    if (lv_obj_check_type(obj, &lv_label_class)) return lv_label_get_text(obj);
#if LV_USE_SPAN
    if (lv_obj_check_type(obj, &lv_spangroup_class)) {
        P::String s;
        for (uint32_t i = 0; i < lv_spangroup_get_span_count(obj); ++i) {
            const lv_span_t* span = lv_spangroup_get_child(obj, static_cast<int32_t>(i));
            if (span && span->txt) s += span->txt;  // LVGL 9.2 has no getter for it
        }
        return s;
    }
#endif
    const bool control = forms.toggle(obj) || lv_obj_check_type(obj, &lv_textarea_class);
    if (control)
        return "";  // its label is not text of the page
    P::String s;
    const uint32_t n = static_cast<uint32_t>(lv_obj_get_child_count(obj));
    for (uint32_t i = 0; i < n; ++i) s += getText(lv_obj_get_child(obj, static_cast<int32_t>(i)));
    return s;
}

bool setChecked(lv_obj_t* obj, bool on) { return forms.setChecked(obj, on); }
void labelFor(lv_obj_t* label, const char* id) { forms.link(label, id); }
void labelControl(lv_obj_t* label, lv_obj_t* control) { forms.link(label, control); }
lv_obj_t* firstControl(lv_obj_t* o) { return o ? forms.firstControl(o) : nullptr; }

bool hasMarkup(const char* s, const char* e, bool controls) {
    if (!s || e <= s) return false;
    UI::TagReader reader(std::string_view(s, static_cast<size_t>(e - s)));
    UI::StartTag tag;
    bool any = false;
    for (UI::TagReader::Step step; (step = reader.next(tag)) != UI::TagReader::Step::End;) {
        if (step != UI::TagReader::Step::Tag) continue;
        const char* n = tag.name.c_str();
        const TagInfo* ti = info(n);
        const bool phrasing = (ti && ti->kind == Kind::Inline) || is(n, "br") || is(n, "wbr") || is(n, "img") || is(n, "picture");
        const bool control = controls && (is(n, "input") || is(n, "textarea") || is(n, "meter") || is(n, "progress"));
        if (!phrasing && !control) return false;
        any = true;
    }
    return any;
}

lv_obj_t* richText(lv_obj_t* parent, const char* s, const char* e, bool fit) {
    if (!parent || !s || e <= s) return nullptr;
    TagRef owner;  // no attributes: no CSS or id of its own (the label or button has those); it keeps {var} live
    owner.name = "#text";
    owner.astart = owner.aend = "";
    owner.cstart = s;
    owner.cend = e;
    const uint32_t before = lv_obj_get_child_count(parent);
    Seg seg(parent, defaultContext, &owner, TextLook{});
    walk(s, e, seg, plainStyle(), true);
    seg.flush();
    if (lv_obj_get_child_count(parent) == before) return nullptr;  // nothing to show
    lv_obj_t* o = lv_obj_get_child(parent, -1);
    if (fit) {  // a button's text: one line, as wide as it is
        lv_obj_set_width(o, LV_SIZE_CONTENT);
#if LV_USE_SPAN
        if (lv_obj_check_type(o, &lv_spangroup_class)) lv_spangroup_set_mode(o, LV_SPAN_MODE_EXPAND);
#endif
    }
    return o;
}

void reset() {
    forms.clear();
    boxes.clear();
}

const char* inlineRun(const char* p, const char* end, lv_obj_t* parent) {
    bool any = false;
    const char* e = runEnd(p, end, any);
    if (!any) return p;
    LOG_D(Log::UI, "html: inline run, %d bytes", static_cast<int>(e - p));
    Seg seg(flowParent(parent), defaultContext);
    walk(p, e, seg, plainStyle(), false);
    seg.flush();
    return e;
}

// dir="rtl", as far as the watch's fonts need it (they have no right-to-left letters): lines sit at
// the right; table columns, list markers and words in a row start from the right, as LVGL flex
// follows base_dir; base_dir and text_align are inherited, as dir is. dir="ltr" undoes it inside;
// dir="auto" is ltr for these letters.
void applyDir(lv_obj_t* obj, const char* dir) {
    if (!dir || !dir[0]) return;
    const P::String d = lower(P::String(dir));
    if (d != "rtl" && d != "ltr") return;
    const bool rtl = d == "rtl";
    lv_obj_set_style_base_dir(obj, rtl ? LV_BASE_DIR_RTL : LV_BASE_DIR_LTR, LV_PART_MAIN);
#if !defined(LVGL_MOCK_ENABLED)
    lv_style_value_t v;  // an alignment of its own (a caption is centred) stays
    if (lv_obj_get_local_style_prop(obj, LV_STYLE_TEXT_ALIGN, &v, LV_PART_MAIN) == LV_STYLE_RES_FOUND) return;
#endif
    lv_obj_set_style_text_align(obj, rtl ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
}

void makeFlow(lv_obj_t* container) {
    lv_obj_set_flex_flow(container, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(container, 0, LV_PART_MAIN);  // its blocks' margins are between them
}

void renderContent(const char* html, size_t len, lv_obj_t* container, bool inheritText) {
    if (!inheritText)
        textDefaults(container);
    const bool intrinsic = inheritText && g_core.app().isHtmlDocument() &&
                           lv_obj_get_style_width(container, 0) == LV_SIZE_CONTENT;
    if (!intrinsic)
        fillWidth(container);
    if (!boxes.contains(container))
        boxes.track(container, onFlowLayout);
    const LayoutContext ctx{false, LessThan::Source, listDepthOf(container)};
    Seg seg(container, ctx);
    walk(html, html + len, seg, plainStyle(), false);
    seg.flush();
#ifndef LVGL_MOCK_ENABLED
    arrangeFloats(container);
#endif
    if (intrinsic)
        shrinkLine(container);
    // As in renderInto, the caller is still building the enclosing block.
    // Writing its used margin now would make noteBlock read it back as CSS.
    collapse(container);
}

}  // namespace HtmlFlow
