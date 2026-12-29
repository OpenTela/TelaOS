/**
 * html_parser.cpp - Modern C++ HTML/XML parser implementation
 */

#include "ui/html_parser.h"
#include "ui/css_colors.h"
#include "ui/ui_types.h"
#include "ui/xml_utils.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace UI {

using namespace Tag;

namespace {

// HTML void elements: no content, no end tag (<br>, <img src="...">)
bool isVoidElement(const P::String& tag) {
    static const char* const kVoid[] = {"area", "base", "br",   "col",   "embed", "frame", "hr",  "img",
                                        "input", "link", "meta", "param", "source", "track", "wbr"};
    for (const char* v : kVoid) {
        if (tag == v) return true;
    }
    return false;
}

using Text = std::string_view;

P::String lower(Text text) {
    P::String result(text);
    for (char& c : result)
        c = XmlUtils::lowerAscii(c);
    return result;
}

Text trim(Text text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
        text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
        text.remove_suffix(1);
    return text;
}

}  // namespace

// ============ ATTRIBUTE ============

int Attribute::toInt(int def) const {
    if (value.empty()) return def;
    return std::atoi(value.c_str());
}

float Attribute::toFloat(float def) const {
    if (value.empty()) return def;
    return static_cast<float>(std::atof(value.c_str()));
}

bool Attribute::toBool(bool def) const {
    if (value.empty()) return def;
    char c = value[0];
    return c == 't' || c == 'T' || c == '1' || c == 'y' || c == 'Y';
}

// ============ ELEMENT ============

bool ParsedElement::has(std::string_view name) const {
    return attrs.find(lower(name)) != attrs.end();
}

std::string_view ParsedElement::get(std::string_view name, std::string_view def) const {
    auto it = attrs.find(lower(name));
    if (it != attrs.end()) {
        return it->second;
    }
    return def;
}

int ParsedElement::getInt(std::string_view name, int def) const {
    auto it = attrs.find(lower(name));
    if (it != attrs.end() && !it->second.empty()) {
        return std::atoi(it->second.c_str());
    }
    return def;
}

float ParsedElement::getFloat(std::string_view name, float def) const {
    auto it = attrs.find(lower(name));
    if (it != attrs.end() && !it->second.empty()) {
        return static_cast<float>(std::atof(it->second.c_str()));
    }
    return def;
}

bool ParsedElement::getBool(std::string_view name, bool def) const {
    auto it = attrs.find(lower(name));
    if (it != attrs.end() && !it->second.empty()) {
        char c = it->second[0];
        return c == 't' || c == 'T' || c == '1' || c == 'y' || c == 'Y';
    }
    return def;
}

const ParsedElement* ParsedElement::find(std::string_view t) const {
    for (const auto& child : children) {
        if (child.tag == t) return &child;
    }
    return nullptr;
}

std::vector<const ParsedElement*> ParsedElement::findAll(std::string_view t) const {
    std::vector<const ParsedElement*> result;
    for (const auto& child : children) {
        if (child.tag == t) result.push_back(&child);
    }
    return result;
}

// Tokenization is independent of the tree. Open nodes are stable because
// a parent's children only grow when the previous child is already closed.
static ParsedElement buildTree(Text html, bool headerOnly) {
    using namespace XmlUtils;
    ParsedElement root;
    root.tag = "root";
    P::Array<ParsedElement*> open{&root};
    MarkupReader reader(html);
    while (!reader.done()) {
        const auto start = reader.position();
        const auto token = reader.next();
        if (open.size() > 1)
            open.back()->text += trim(html.substr(start, token.start - start));
        if (token.kind == Markup::End)
            break;
        if (token.kind == Markup::Skip)
            continue;
        auto name = lower(token.name);
        if (token.kind == Markup::Close) {
            // An ancestor's end tag implicitly closes intervening elements.
            // Ignore a stray end tag inside a document.
            if (open.size() == 1)
                break;
            size_t i = open.size() - 1;
            while (i && open[i]->tag != name)
                --i;
            if (i)
                open.resize(i);
            continue;
        }
        auto& elem = open.back()->children.emplace_back();
        elem.tag = std::move(name);
        XmlUtils::Attribute attr;
        auto attrs = token.attrs;
        if (token.selfClosing())
            attrs.remove_suffix(1);
        AttributeReader attributes(attrs);
        while (attributes.next(attr))
            elem.attrs.try_emplace(lower(attr.name), attr.value.data() ? attr.value : Text("true"));
        if (token.selfClosing() || isVoidElement(elem.tag))
            continue;
        const bool raw = rawText(elem.tag);
        const bool skipBody = headerOnly && (elem.tag == "ui" || elem.tag == "templates");
        if (raw || skipBody) {
            const auto body = reader.readContent(elem.tag, skipBody);
            if (!body)
                break;
            if (raw)
                elem.text.assign(body->data(), body->size());
            continue;
        }
        open.push_back(&elem);
    }
    return root;
}

ParsedElement Parser::parse(Text html) { return buildTree(html, false); }

ParsedElement Parser::parseHeader(Text html) { return buildTree(html, true); }

void Parser::forEach(std::string_view html, 
                     std::function<void(const ParsedElement&)> callback) {
    ParsedElement root = parse(html);
    for (const auto& child : root.children) {
        callback(child);
    }
}

std::optional<ParsedElement> Parser::findSection(Text html, Text tag) {
    const auto root = parse(html);
    P::Array<const ParsedElement*> pending{&root};
    while (!pending.empty()) {
        const auto* node = pending.back();
        pending.pop_back();
        if (node != &root && node->tag == tag)
            return *node;
        for (auto i = node->children.rbegin(); i != node->children.rend(); ++i)
            pending.push_back(&*i);
    }
    return std::nullopt;
}

Text Parser::extractSection(Text html, Text tag) {
    XmlUtils::MarkupReader reader(html);
    while (!reader.done()) {
        const auto token = reader.next();
        if (token.kind != XmlUtils::Markup::Open || token.selfClosing())
            continue;
        if (token.name != tag && !XmlUtils::rawText(token.name))
            continue;
        const auto body = reader.readContent(token.name);
        if (!body)
            break;
        if (token.name == tag)
            return *body;
    }
    return {};
}

// ============ STYLE PARSER ============

std::vector<StyleProperty> StyleParser::parse(Text style) {
    enum class State { Name, Value, Single, Double, EscapeSingle, EscapeDouble };
    auto state = State::Name;
    std::vector<StyleProperty> props;
    Text name;
    size_t start = 0;
    for (size_t pos = 0; pos <= style.size(); ++pos) {
        const char c = pos == style.size() ? ';' : style[pos];
        switch (state) {
            case State::Name:
                if (c == ':') {
                    name = trim(style.substr(start, pos - start));
                    state = State::Value;
                }
                if (c == ':' || c == ';')
                    start = pos + 1;
                break;
            case State::Value:
                if (c == '\'')
                    state = State::Single;
                else if (c == '"')
                    state = State::Double;
                else if (c == ';') {
                    if (!name.empty())
                        props.push_back({P::String(name), P::String(trim(style.substr(start, pos - start)))});
                    start = pos + 1;
                    state = State::Name;
                }
                break;
            case State::Single:
                state = c == '\\' ? State::EscapeSingle : c == '\'' ? State::Value : state;
                break;
            case State::Double:
                state = c == '\\' ? State::EscapeDouble : c == '"' ? State::Value : state;
                break;
            case State::EscapeSingle:
                state = State::Single;
                break;
            case State::EscapeDouble:
                state = State::Double;
                break;
        }
    }
    return props;
}

P::Map<P::String, P::String> StyleParser::parseToMap(std::string_view style) {
    P::Map<P::String, P::String> result;
    for (auto& prop : parse(style)) {
        result[std::move(prop.name)] = std::move(prop.value);
    }
    return result;
}

uint32_t StyleParser::parseColor(std::string_view color) {
    if (color.empty()) return 0x000000;
    
    // Skip #
    if (color[0] == '#') color = color.substr(1);
    
    // Named colors: all 148 CSS names (css_colors.h)
    uint32_t named;
    if (cssNamedColor(color, named)) return named;
    
    // Hex - use stack buffer, no heap alloc
    char buf[8];
    
    if (color.size() == 6) {
        memcpy(buf, color.data(), 6);
        buf[6] = '\0';
        return static_cast<uint32_t>(std::strtoul(buf, nullptr, 16));
    }
    
    // Short hex (#RGB -> #RRGGBB)
    if (color.size() == 3) {
        buf[0] = color[0]; buf[1] = '\0';
        uint32_t r = static_cast<uint32_t>(std::strtoul(buf, nullptr, 16));
        buf[0] = color[1];
        uint32_t g = static_cast<uint32_t>(std::strtoul(buf, nullptr, 16));
        buf[0] = color[2];
        uint32_t b = static_cast<uint32_t>(std::strtoul(buf, nullptr, 16));
        return (r << 20) | (r << 16) | (g << 12) | (g << 8) | (b << 4) | b;
    }
    
    return 0x000000;
}

int StyleParser::parseSize(std::string_view size) {
    if (size.empty()) return 0;
    // Stack buffer for atoi
    char buf[16];
    size_t len = size.size() < 15 ? size.size() : 15;
    memcpy(buf, size.data(), len);
    buf[len] = '\0';
    return std::atoi(buf);  // Ignores "px", "%", etc.
}

// StyleProperty::toInt() and toColor() are implemented in ui_types.cpp

} // namespace UI
