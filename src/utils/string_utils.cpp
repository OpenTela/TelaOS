#include "utils/string_utils.h"
#include "utils/html_entities.h"
#include <algorithm>
#include <cctype>
#include <cstring>

namespace UI {
namespace StringUtils {

void trim(P::String& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) start++;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) end--;
    if (start > 0 || end < s.size()) {
        s = P::String(s.data() + start, end - start);
    }
}

P::String trimmed(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) {
        sv.remove_suffix(1);
    }
    return P::String(sv.data(), sv.size());
}

void toLower(P::String& s) {
    for (size_t i = 0; i < s.size(); ++i) {
        s[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
    }
}

P::String toLowerCopy(std::string_view sv) {
    P::String result(sv.data(), sv.size());
    toLower(result);
    return result;
}

bool contains(std::string_view s, char c) {
    return s.find(c) != std::string_view::npos;
}

bool contains(std::string_view haystack, std::string_view needle) {
    return haystack.find(needle) != std::string_view::npos;
}

bool toBool(const char* s) {
    if (!s || !s[0]) return false;
    return (s[0] == 't' || s[0] == 'T' || s[0] == '1');
}

bool toBool(std::string_view sv) {
    if (sv.empty()) return false;
    return (sv[0] == 't' || sv[0] == 'T' || sv[0] == '1');
}

bool equals(const char* a, const char* b) {
    if (!a || !b) return false;
    return std::strcmp(a, b) == 0;
}

bool equals(std::string_view a, const char* b) {
    return a == b;
}

bool equalsIgnoreCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != 
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

void appendUtf8(P::String& out, uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

namespace {
using namespace HtmlEntities;

bool nameChar(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

int lookup(std::string_view key) {
    int lo = 0, hi = static_cast<int>(sizeof(kIndex) / sizeof(kIndex[0])) - 1;
    while (lo < hi) {
        const int mid = (lo + hi) / 2;
        const int start = kIndex[mid].name;
        const std::string_view name(kNames + start, kIndex[mid + 1].name - start);
        const int cmp = key.compare(name);
        if (!cmp)
            return kIndex[mid].value;
        if (cmp < 0)
            hi = mid;
        else
            lo = mid + 1;
    }
    return -1;
}

uint32_t numericValue(uint32_t cp) {
    // HTML's numeric character reference end state remaps old C1 bytes.
    constexpr uint16_t c1[] = {
        0x20ac, 0x81, 0x201a, 0x192, 0x201e, 0x2026, 0x2020, 0x2021,
        0x2c6, 0x2030, 0x160, 0x2039, 0x152, 0x8d, 0x17d, 0x8f,
        0x90, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
        0x2dc, 0x2122, 0x161, 0x203a, 0x153, 0x9d, 0x17e, 0x178
    };
    if (!cp || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
        return 0xfffd;
    return cp >= 0x80 && cp <= 0x9f ? c1[cp - 0x80] : cp;
}

int digit(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return 16;
}
}  // namespace

// p points to '&'. On a miss consume only that character: the next '&'
// can still start a reference. Never reinterpret the decoded result.
const char* decodeEntity(const char* p, const char* end, P::String& out, EntityContext context) {
    const char* start = p + 1;
    const bool app = context == EntityContext::App;
    if (start < end && *start == '#') {
        const char* q = start + 1;
        const bool hex = q < end && (*q == 'x' || *q == 'X');
        if (hex)
            ++q;
        const int radix = hex ? 16 : 10;
        const auto* digits = q;
        uint32_t cp = 0;
        while (q < end && digit(*q) < radix) {
            if (cp <= 0x10ffff)
                cp = cp * radix + digit(*q);
            ++q;
        }
        const bool semi = q < end && *q == ';';
        if (q != digits && (semi || !app)) {
            appendUtf8(out, numericValue(cp));
            return q + semi;
        }
    } else {
        const char* q = start;
        while (q < end && q - start < kLongest && nameChar(*q)) ++q;
        const int length = static_cast<int>(q - start);
        if (length && q < end && *q == ';') {
            const std::string_view name(start, length);
            const int index = lookup(name);
            if (index >= 0) {
                if (app && name == "nbsp")
                    out += ' ';
                else
                    out += kValues + (index & 0x7fff);
                return q + 1;
            }
        }
        // Only a subset of names may omit ';'. Use the longest valid prefix.
        for (int n = app ? 0 : std::min(length, kLegacy); n > 0; --n) {
            const int index = lookup(std::string_view(start, n));
            if (index < 0 || !(index & 0x8000))
                continue;
            const auto* next = start + n;
            const bool ambiguousAttribute = context == EntityContext::Attribute && next < end &&
                (*next == '=' || nameChar(*next));
            if (ambiguousAttribute)
                break;
            out += kValues + (index & 0x7fff);
            return next;
        }
    }
    out += '&';
    return start;
}

P::String decodeEntities(const P::String& s, EntityContext context) {
    if (s.find('&') == P::String::npos)
        return s;
    P::String out;
    out.reserve(s.size());
    const char* end = s.data() + s.size();
    for (auto* p = s.data(); p < end;) {
        if (*p == '&')
            p = decodeEntity(p, end, out, context);
        else
            out += *p++;
    }
    return out;
}

void appendInt(P::String& s, long n) {
    char digits[24];
    int count = 0;
    unsigned long v = n < 0 ? 0UL - static_cast<unsigned long>(n) : static_cast<unsigned long>(n);
    do {
        digits[count++] = static_cast<char>('0' + v % 10);
        v /= 10;
    } while (v);
    if (n < 0)
        s += '-';
    while (count)
        s += digits[--count];
}

} // namespace StringUtils
} // namespace UI
