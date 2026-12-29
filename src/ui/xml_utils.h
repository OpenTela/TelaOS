#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <cstddef>
#include <cstdint>
#include "utils/psram_alloc.h"

namespace UI {
namespace XmlUtils {

constexpr char lowerAscii(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

// All views alias the source. Reading a token needs no allocation or DOM.
struct Attribute {
    size_t start = 0, end = 0;
    std::string_view name, value;
};
bool nextAttribute(std::string_view text, size_t& pos, Attribute& attr);

class AttributeReader {
public:
    explicit AttributeReader(std::string_view text) : text(text) {}
    bool next(Attribute& attr) { return nextAttribute(text, pos, attr); }
    // HTML names are ASCII case insensitive. Repeated calls find duplicates.
    bool find(std::string_view name, Attribute& attr);

private:
    std::string_view text;
    size_t pos = 0;
};

struct Markup {
    enum Kind { Open, Close, Skip, End } kind = End;
    size_t start = 0;
    std::string_view name, attrs;
    bool selfClosing() const { return !attrs.empty() && attrs.back() == '/'; }
};
Markup nextMarkup(std::string_view text, size_t& pos);
bool rawText(std::string_view name);
// TagsOnly is valid only after the document pass proved that every '<'
// starts a tag. Arbitrary input, including BAX and fragments, defaults to Source.
enum class LessThan : uint8_t { Source, TagsOnly };
size_t closingTag(std::string_view text, size_t pos, std::string_view name, bool nested,
                  size_t* after = nullptr, LessThan mode = LessThan::Source);

// A non-owning cursor over the shared lexer. A missing end tag leaves the
// cursor in place so the caller can still read the following siblings.
class MarkupReader {
public:
    explicit MarkupReader(std::string_view text) : text(text) {}
    Markup next() { return nextMarkup(text, pos); }
    bool done() const { return pos >= text.size(); }
    size_t position() const { return pos; }
    std::string_view rest() const { return text.substr(pos); }
    void skip(size_t n) { pos = n < text.size() - pos ? pos + n : text.size(); }

    // An implied end, if present, points into rest() at the next sibling.
    std::optional<std::string_view> readContent(std::string_view name, bool nested = true,
                                                const char* implied = nullptr);

private:
    std::string_view text;
    size_t pos = 0;
};

// Tag search
const char* findTagOpen(const char* p, const char* tag);
const char* findTagClose(const char* p, const char* tag);
// First '>' outside attribute quotes, or the end of the range/string.
const char* attributesEnd(const char* p, const char* end = nullptr);

// Tag length helpers
size_t tagOpenLen(const char* tag);
size_t tagCloseLen(const char* tag);

// Attribute extraction
P::String getAttr(const char* start, const char* end, const char* name);
const char* getAttr(const char* start, const char* end, const char* name, char* out, size_t maxLen);
bool hasAttr(const char* start, const char* end, const char* name);
int getAttrInt(const char* start, const char* end, const char* name, int defaultVal = 0);
bool getAttrBool(const char* start, const char* end, const char* name, bool defaultVal = false);

} // namespace XmlUtils
} // namespace UI
