#include "ui/xml_utils.h"
#include <cstring>
#include <cctype>
#include <cstdlib>
#include <algorithm>

namespace UI {
namespace XmlUtils {

namespace {
using Text = std::string_view;
constexpr bool space(char c) {
    return c == ' ' || (c >= '\t' && c <= '\r');
}

// Each run of equal transitions is consumed together. With a known bound,
// memchr can jump to the end of a quoted value. The two specializations
// share the grammar and only the attribute iterator records source spans.
enum class State { Between, Name, AfterName, BeforeValue, Bare, Single, Double };

template<bool one>
inline const char* scan(const char* p, const char* end, const char* base, Attribute* attr) {
    using S = State;
    auto state = S::Between;
    const char* start = p;
    while (true) {
        switch (state) {
            case S::Between:
                while (p != end && (space(*p) || *p == '/' || *p == '=' || (one && *p == '>')))
                    ++p;
                if (p == end || !*p || *p == '>')
                    return p;
                start = p++;
                state = S::Name;
                break;
            case S::Name:
                while (p != end && *p && !space(*p) && *p != '=' && *p != '/' && *p != '>')
                    ++p;
                if constexpr (one) {
                    attr->start = start - base;
                    attr->end = p - base;
                    attr->name = Text(start, p - start);
                }
                state = S::AfterName;
                break;
            case S::AfterName:
                while (p != end && space(*p))
                    ++p;
                if (p != end && *p == '=') {
                    ++p;
                    state = S::BeforeValue;
                } else if constexpr (one) {
                    return p;  // boolean, leave the next name unread
                } else {
                    state = S::Between;
                }
                break;
            case S::BeforeValue:
                while (p != end && space(*p))
                    ++p;
                state = S::Bare;
                if (p != end && (*p == '"' || *p == '\''))
                    state = *p++ == '"' ? S::Double : S::Single;
                start = p;
                break;
            case S::Bare:
                while (p != end && *p && !space(*p) && *p != '>')
                    ++p;
                if constexpr (one) {
                    attr->value = Text(start, p - start);
                    attr->end = p - base;
                    return p;
                }
                state = S::Between;
                break;
            case S::Single:
            case S::Double: {
                const char quote = state == S::Single ? '\'' : '"';
                if (end) {
                    const auto* stop = static_cast<const char*>(std::memchr(p, quote, end - p));
                    p = stop ? stop : end;
                } else {
                    while (*p && *p != quote)
                        ++p;
                }
                if constexpr (one)
                    attr->value = Text(start, p - start);
                if (p != end && *p == quote)
                    ++p;
                if constexpr (one) {
                    attr->end = p - base;
                    return p;
                }
                state = S::Between;
                break;
            }
        }
    }
}

bool sameName(Text a, Text b) {
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (lowerAscii(a[i]) != lowerAscii(b[i]))
            return false;
    }
    return true;
}

// Most widget properties are absent. Skip the lexer if the name cannot occur.
// A hit can still be inside a quoted value. Only AttributeReader decides that.
bool mayContainName(Text text, Text key) {
    if (key.empty() || text.size() < key.size())
        return false;
    // Bit 5 folds ASCII letters cheaply. Nonletters can only cause an extra
    // comparison, since sameName below checks the complete name.
    const auto folded = [](unsigned char ch) { return ch | 0x20; };
    const auto first = folded(key.front());
    const size_t count = text.size() - key.size() + 1;
    for (size_t i = 0; i < count; ++i) {
        if (folded(text[i]) != first)
            continue;
        const Text candidate(text.data() + i, key.size());
        if (sameName(candidate, key))
            return true;
    }
    return false;
}

}  // namespace

bool rawText(Text name) {
    return sameName(name, "script") || sameName(name, "style") || sameName(name, "textarea") ||
           sameName(name, "title") || sameName(name, "xmp") || sameName(name, "plaintext");
}

const char* attributesEnd(const char* p, const char* end) {
    return scan<false>(p, end, nullptr, nullptr);
}

bool nextAttribute(Text text, size_t& pos, Attribute& attr) {
    attr = {};
    if (pos >= text.size())
        return false;
    const auto* base = text.data();
    pos = scan<true>(base + pos, base + text.size(), base, &attr) - base;
    return !attr.name.empty();
}

bool AttributeReader::find(Text name, Attribute& attr) {
    while (next(attr)) {
        if (sameName(attr.name, name))
            return true;
    }
    return false;
}

// A run of text is a single transition. Do not visit each byte of a
// paragraph or an inlined resource just to find the next '<'.
Markup nextMarkup(Text text, size_t& pos) {
    enum class Scan { Less, Name, Closing, Comment };
    Markup token;
    const auto n = text.size();
    token.start = pos;
    if (pos >= n || text[pos] != '<') {
        pos = text.find('<', pos);
        if (pos == Text::npos) {
            token.start = pos = n;
            return token;
        }
        token.start = pos;
    }
    ++pos;
    auto state = Scan::Less;
    while (pos < n) {
        const auto c = text[pos];
        switch (state) {
            case Scan::Less:
                if (c == '/') {
                    state = Scan::Closing;
                    ++pos;
                } else if (c == '!' && text.substr(pos, 3) == "!--") {
                    state = Scan::Comment;
                    pos += 3;
                } else if (c == '<' || c == '>' || space(c)) {
                    token.kind = Markup::Skip;
                    return token;
                } else {
                    state = Scan::Name;
                }
                break;
            case Scan::Comment: {
                const auto stop = text.find("-->", pos);
                pos = stop == Text::npos ? n : stop + 3;
                token.kind = Markup::Skip;
                return token;
            }
            case Scan::Name:
            case Scan::Closing: {
                const auto first = pos;
                while (pos < n && text[pos] != '>' && text[pos] != '/' && !space(text[pos]))
                    ++pos;
                token.name = text.substr(first, pos - first);
                const auto* limit = text.data() + n;
                const auto* start = text.data() + pos;
                const auto* gt = start;
                if (pos < n && *start != '>')
                    gt = attributesEnd(start, limit);
                if (gt == limit || *gt != '>') {
                    pos = n;
                    return token;
                }
                token.attrs = Text(start, gt - start);
                pos = gt - text.data() + 1;
                const bool special = token.name.empty() || c == '!' || c == '?';
                token.kind = special ? Markup::Skip : state == Scan::Closing ? Markup::Close : Markup::Open;
                return token;
            }
        }
    }
    return token;
}

// Raw text has no inner markup. Only the matching closing tag ends it.
static size_t rawClose(Text text, size_t pos, Text name, size_t* after = nullptr) {
    enum class Scan { Body, Less, Name, Boundary };
    auto state = Scan::Body;
    size_t start = 0, first = 0;
    while (pos < text.size()) {
        if (state == Scan::Body) {
            pos = text.find('<', pos);
            if (pos == Text::npos)
                break;
        }
        const auto c = text[pos];
        if (c == '<') {
            start = pos;
            state = Scan::Less;
        } else if (state == Scan::Less) {
            first = pos + 1;
            state = c == '/' ? Scan::Name : Scan::Body;
        } else if (state == Scan::Name && pos + 1 == first + name.size()) {
            state = sameName(text.substr(first, name.size()), name) ? Scan::Boundary : Scan::Body;
        } else if (state == Scan::Boundary) {
            if (space(c) || c == '/' || c == '>') {
                const auto* limit = text.data() + text.size();
                const auto* end = attributesEnd(text.data() + pos, limit);
                if (end == limit || *end != '>')
                    break;
                if (after)
                    *after = end - text.data() + 1;
                return start;
            }
            state = Scan::Body;
        }
        ++pos;
    }
    return Text::npos;
}

static void skipRaw(Text text, size_t& pos, const Markup& token) {
    const bool body = token.kind == Markup::Open && !token.selfClosing() && rawText(token.name);
    if (!body)
        return;
    const auto close = rawClose(text, pos, token.name);
    pos = close == Text::npos ? text.size() : close;
}

// Nesting is counted over complete tokens. Tag-shaped text in comments,
// quoted attributes or a script cannot close a container.
size_t closingTag(Text text, size_t pos, Text name, bool nested, size_t* after, LessThan mode) {
    if (after)
        *after = text.size();
    if (rawText(name))
        return rawClose(text, pos, name, after);
    size_t depth = 1;
    while (pos < text.size()) {
        // Leaf elements usually end at the very first '<'. Accept only a
        // complete end tag here. Anything else goes through the full lexer.
        const auto lt = text[pos] == '<' ? pos : text.find('<', pos);
        if (lt == Text::npos)
            break;
        if (mode == LessThan::TagsOnly) {
            // Inside an already scanned HTML buffer we can skip unrelated
            // tags in bulk, including all of their attribute values.
            const bool closing = lt + 1 < text.size() && text[lt + 1] == '/';
            const auto first = lt + (closing ? 2 : 1);
            if (first >= text.size())
                break;
            const bool candidate = (closing || nested) && sameName(text.substr(first, name.size()), name);
            if (!candidate) {
                pos = first;
                continue;
            }
        }
        pos = lt;
        const auto gt = lt + 2 + name.size();
        if (gt < text.size() && text[lt + 1] == '/' && text[gt] == '>') {
            if (sameName(text.substr(lt + 2, name.size()), name)) {
                pos = gt + 1;
                if (--depth)
                    continue;
                if (after)
                    *after = pos;
                return lt;
            }
        }
        const auto token = nextMarkup(text, pos);
        if (!sameName(token.name, name)) {
            skipRaw(text, pos, token);
            continue;
        }
        const bool open = nested && token.kind == Markup::Open && !token.selfClosing();
        if (open)
            ++depth;
        else if (token.kind == Markup::Close && --depth == 0) {
            if (after)
                *after = pos;
            return token.start;
        }
    }
    return Text::npos;
}

std::optional<Text> MarkupReader::readContent(Text name, bool nested, const char* implied) {
    size_t after;
    auto close = closingTag(text, pos, name, nested, &after);
    if (implied) {
        const auto sibling = static_cast<size_t>(implied - text.data());
        if (sibling < close)
            close = after = sibling;
    }
    if (close == Text::npos)
        return std::nullopt;
    const auto body = text.substr(pos, close - pos);
    pos = after;
    return body;
}

const char* findTagOpen(const char* p, const char* tag) {
    if (!p || !tag)
        return nullptr;
    Text text(p);
    size_t pos = 0;
    while (pos < text.size()) {
        const auto token = nextMarkup(text, pos);
        if (token.kind == Markup::Open && token.name == tag)
            return p + token.start;
        skipRaw(text, pos, token);
    }
    return nullptr;
}

const char* findTagClose(const char* p, const char* tag) {
    if (!p || !tag)
        return nullptr;
    const auto close = closingTag(p, 0, tag, true);
    return close == Text::npos ? nullptr : p + close;
}

size_t tagOpenLen(const char* tag) {
    return std::strlen(tag) + 1;
}

size_t tagCloseLen(const char* tag) {
    return std::strlen(tag) + 3;
}

P::String getAttr(const char* start, const char* end, const char* name) {
    if (!start || !end || !name || start >= end)
        return {};
    const Text text(start, static_cast<size_t>(end - start));
    const Text key(name);
    if (!mayContainName(text, key))
        return {};
    Attribute attr;
    if (AttributeReader(text).find(key, attr))
        return P::String(attr.value);
    return {};
}

const char* getAttr(const char* start, const char* end, const char* name, char* out, size_t maxLen) {
    out[0] = '\0';
    P::String value = getAttr(start, end, name);
    if (value.empty()) return nullptr;
    
    size_t copyLen = std::min(value.size(), maxLen - 1);
    std::strncpy(out, value.c_str(), copyLen);
    out[copyLen] = '\0';
    return out;
}

bool hasAttr(const char* start, const char* end, const char* name) {
    if (!start || !end || !name || start >= end)
        return false;
    Attribute attr;
    return AttributeReader(Text(start, end - start)).find(name, attr);
}

int getAttrInt(const char* start, const char* end, const char* name, int defaultVal) {
    P::String val = getAttr(start, end, name);
    if (val.empty()) return defaultVal;
    return std::atoi(val.c_str());
}

bool getAttrBool(const char* start, const char* end, const char* name, bool defaultVal) {
    P::String val = getAttr(start, end, name);
    if (val.empty()) return defaultVal;
    return (val[0] == 't' || val[0] == 'T' || val[0] == '1');
}

} // namespace XmlUtils
} // namespace UI
