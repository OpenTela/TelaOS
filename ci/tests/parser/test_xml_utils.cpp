/**
 * test_xml_utils.cpp — Unit tests for XML utility functions
 *
 * Tests findTagOpen, findTagClose, getAttr, getAttrInt, getAttrBool
 */

#include <cstdio>
#include <cstring>
#include "lvgl.h"
#include "lvgl_mock.h"
#include "ui/xml_utils.h"

using namespace UI::XmlUtils;

// Exercise all short sequences of separators, quotes and ordinary bytes.
// Both scanners must stay inside the supplied slice and make progress.
static bool boundedScans(std::string_view input) {
    const auto* limit = attributesEnd(input.data(), input.data() + input.size());
    if (limit < input.data() || limit > input.data() + input.size())
        return false;
    if (limit < input.data() + input.size() && *limit != '>')
        return false;
    const auto attrs = input.substr(0, limit - input.data());
    size_t pos = 0;
    Attribute a;
    while (pos < attrs.size()) {
        const auto start = pos;
        if (!nextAttribute(attrs, pos, a))
            break;
        const bool inside = a.start >= start && a.end <= pos && pos <= attrs.size();
        if (!inside || pos <= start || a.name.empty())
            return false;
        const auto* key = attrs.data() + a.start;
        const auto* last = attrs.data() + a.end;
        if (a.name.data() != key || key + a.name.size() > last)
            return false;
        if (!a.value.data())
            continue;
        const auto* value = a.value.data();
        if (value < key + a.name.size() || value + a.value.size() > last)
            return false;
    }
    pos = 0;
    while (pos < input.size()) {
        const auto start = pos;
        const auto token = nextMarkup(input, pos);
        if (pos <= start || pos > input.size())
            return false;
        const bool valid = token.start >= start && token.start < pos;
        if (token.kind != Markup::End && !valid)
            return false;
    }
    return true;
}

#define TEST(name) printf("  %-55s ", name); total++;
#define PASS() do { printf("✓\n"); passed++; } while(0)
#define FAIL(msg) do { printf("✗ %s\n", msg); } while(0)

int main() {
    printf("=== XML UTILS TESTS ===\n\n");
    int passed = 0, total = 0;

    TEST("missing and empty bodies leave different cursor positions") {
        MarkupReader reader("<p><b></b><i/>");
        const auto first = reader.next();
        const auto missing = reader.readContent(first.name);
        const bool kept = !missing && reader.rest() == "<b></b><i/>";
        const auto second = reader.next();
        const auto empty = reader.readContent(second.name);
        if (kept && empty && empty->empty() && reader.rest() == "<i/>")
            PASS();
        else
            FAIL("lost a sibling");
    }

    TEST("a sibling can end an element before an explicit close") {
        MarkupReader reader("<li>one<li>two</li>");
        reader.next();
        const auto body = reader.readContent("li", true, reader.rest().data() + 3);
        if (body && *body == "one" && reader.rest() == "<li>two</li>")
            PASS();
        else
            FAIL("implied close consumed the next sibling");
    }

    TEST("attribute lookup continues from the last match") {
        AttributeReader attrs(" ID=one x='id=two' id=three");
        Attribute a;
        const bool first = attrs.find("id", a) && a.value == "one";
        const bool second = attrs.find("ID", a) && a.value == "three";
        if (first && second && !attrs.find("id", a))
            PASS();
        else
            FAIL("wrong order or quoted text mistaken for an attribute");
    }

    TEST("all 66,430 sequences up to five bytes stay inside their slice") {
        constexpr std::string_view alphabet = "a1 =/<>'\"";
        char input[5]{};
        bool ok = true;
        size_t variants = 1;
        for (size_t len = 0; len <= sizeof(input) && ok; ++len) {
            for (size_t n = 0; n < variants && ok; ++n) {
                size_t code = n;
                for (size_t i = 0; i < len; ++i) {
                    input[i] = alphabet[code % alphabet.size()];
                    code /= alphabet.size();
                }
                ok = boundedScans({input, len});
            }
            variants *= alphabet.size();
        }
        if (ok)
            PASS();
        else
            FAIL("invalid range or stalled scanner");
    }

    TEST("quoted delimiters are data in both quote styles") {
        constexpr std::string_view text = R"( rule = 'a > b "c"' title="d > e's" id=after >next)";
        const auto* end = attributesEnd(text.data(), text.data() + text.size());
        const bool ok = std::string_view(end) == ">next" && getAttr(text.data(), end, "id") == "after" &&
                        getAttr(text.data(), end, "title") == "d > e's" &&
                        getAttr(text.data(), end, "rule") == "a > b \"c\"";
        if (ok)
            PASS();
        else
            FAIL("quoted delimiter ended a tag");
    }

    TEST("boolean, empty value, path, repeated key and trailing slash") {
        constexpr std::string_view text = " disabled required\tname = \"\" path=/a/b id=one id='two' /";
        size_t pos = 0;
        Attribute a;
        const auto read = [&](std::string_view name, std::string_view value, bool assigned) {
            const auto before = pos;
            return nextAttribute(text, pos, a) && before < pos && a.start >= before && a.end <= pos &&
                   a.name == name && a.value == value && (a.value.data() != nullptr) == assigned;
        };
        const bool ok = read("disabled", "", false) && read("required", "", false) && read("name", "", true) &&
                        read("path", "/a/b", true) && read("id", "one", true) && read("id", "two", true) &&
                        !nextAttribute(text, pos, a) && getAttr(text.data(), text.data()+text.size(), "id") == "one";
        if (ok)
            PASS();
        else
            FAIL("attribute boundaries differ");
    }

    TEST("unquoted apostrophe does not start a quoted value") {
        constexpr std::string_view text = " title=O'Brien data-url=https://host/a/b >OK";
        const auto* end = attributesEnd(text.data());
        const bool ok = std::string_view(end) == ">OK" && getAttr(text.data(), end, "title") == "O'Brien" &&
                        getAttr(text.data(), end, "data-url") == "https://host/a/b";
        if (ok)
            PASS();
        else
            FAIL("bare value lost its delimiter");
    }

    TEST("nested tags, comments, raw text and self-closing siblings") {
        const char* text = R"(<!-- <page> --><script>if (a < b) s = "<page>";</script>
        <page id="real"><page/><div title="</page>">a</div><!-- </page> -->
        <page name='a > b'>child</page></page>tail)";
        const auto* open = findTagOpen(text, "page");
        const auto* close = open ? findTagClose(attributesEnd(open + 5) + 1, "page") : nullptr;
        const bool ok = open && std::string_view(open).substr(0, 15) == "<page id=\"real\"" &&
                        close && std::string_view(close) == "</page>tail";
        if (ok)
            PASS();
        else
            FAIL("data was mistaken for a page");
    }

    TEST("every truncated prefix is bounded and advances") {
        constexpr std::string_view sample = R"(= / hidden x='0 > 1' id="ab>cd" url=/x/y title=)";
        bool ok = true;
        for (size_t len = 0; len <= sample.size(); ++len) {
            const auto text = sample.substr(0, len);
            const auto* end = text.data() + text.size();
            ok &= attributesEnd(text.data(), end) == end;
            size_t pos = 0;
            Attribute a;
            while (pos < len) {
                const auto before = pos;
                if (!nextAttribute(text, pos, a))
                    break;
                if (pos <= before || pos > len || a.end > pos) {
                    ok = false;
                    break;
                }
            }
        }
        if (ok)
            PASS();
        else
            FAIL("stalled or read outside a prefix");
    }

    // === findTagOpen ===
    printf("findTagOpen:\n");

    TEST("find <page in simple doc") {
        const char* html = "<app><page id=\"main\">content</page></app>";
        const char* p = findTagOpen(html, "page");
        if (p && strncmp(p, "<page", 5) == 0) PASS();
        else FAIL(p ? "wrong position" : "not found");
    }

    TEST("find <button in nested") {
        const char* html = "<page><label>hi</label><button id=\"b\">X</button></page>";
        const char* p = findTagOpen(html, "button");
        if (p && strncmp(p, "<button", 7) == 0) PASS();
        else FAIL(p ? "wrong position" : "not found");
    }

    TEST("returns nullptr for missing tag") {
        const char* html = "<page><label>hi</label></page>";
        const char* p = findTagOpen(html, "button");
        if (p == nullptr) PASS();
        else FAIL("should be null");
    }

    TEST("does not match partial: <pages != <page") {
        const char* html = "<pages>content</pages>";
        const char* p = findTagOpen(html, "page");
        if (p == nullptr) PASS();
        else FAIL("should not match <pages");
    }

    TEST("matches self-closing <input/>") {
        const char* html = "<page><input/></page>";
        const char* p = findTagOpen(html, "input");
        if (p && strncmp(p, "<input", 6) == 0) PASS();
        else FAIL(p ? "wrong" : "not found");
    }

    // === findTagClose ===
    printf("\nfindTagClose:\n");

    TEST("find </page> simple") {
        const char* html = "content here</page>rest";
        const char* p = findTagClose(html, "page");
        if (p && strncmp(p, "</page>", 7) == 0) PASS();
        else FAIL(p ? "wrong position" : "not found");
    }

    TEST("handles nested same tags") {
        // Starts at depth=1. <page> bumps to 2. First </page> goes to 1. Second </page> goes to 0.
        const char* html = "<page>inner</page>outer</page>rest";
        const char* p = findTagClose(html, "page");
        // Should return at second </page> (after "outer")
        if (p && strncmp(p, "</page>rest", 11) == 0) PASS();
        else FAIL(p ? "wrong depth" : "not found");
    }

    TEST("returns nullptr if no closing tag") {
        const char* html = "content without closing tag";
        const char* p = findTagClose(html, "page");
        if (p == nullptr) PASS();
        else FAIL("should be null");
    }

    TEST("works with large content (>10000 chars)") {
        // Build a string longer than old MAX_ITERATIONS
        std::string big(15000, 'x');
        big += "</page>";
        const char* p = findTagClose(big.c_str(), "page");
        if (p && strncmp(p, "</page>", 7) == 0) PASS();
        else FAIL(p ? "wrong" : "not found — old limit bug?");
    }

    // === getAttr ===
    printf("\ngetAttr:\n");

    {
        const char* attrs = " id=\"main\" x=\"10%\" bgcolor=\"#fff\" visible=\"{show}\">";
        const char* end = attrs + strlen(attrs) - 1; // before >

        TEST("id = \"main\"") {
            auto val = getAttr(attrs, end, "id");
            if (val == "main") PASS();
            else FAIL(val.c_str());
        }

        TEST("x = \"10%\"") {
            auto val = getAttr(attrs, end, "x");
            if (val == "10%") PASS();
            else FAIL(val.c_str());
        }

        TEST("bgcolor = \"#fff\"") {
            auto val = getAttr(attrs, end, "bgcolor");
            if (val == "#fff") PASS();
            else FAIL(val.c_str());
        }

        TEST("visible = \"{show}\"") {
            auto val = getAttr(attrs, end, "visible");
            if (val == "{show}") PASS();
            else FAIL(val.c_str());
        }

        TEST("missing attr returns empty") {
            auto val = getAttr(attrs, end, "onclick");
            if (val.empty()) PASS();
            else FAIL(val.c_str());
        }
    }

    // An attribute without a value (checked, disabled, open) used to eat the first letter
    // of the next one: <input checked type="checkbox"> had no type, so no checkbox
    {
        const char* attrs = " checked type=\"checkbox\" disabled id=\"x\" open class=\"c\"";
        const char* end = attrs + strlen(attrs);

        TEST("type after `checked`") {
            auto val = getAttr(attrs, end, "type");
            if (val == "checkbox") PASS();
            else FAIL(val.empty() ? "lost" : val.c_str());
        }

        TEST("id after `disabled`") {
            auto val = getAttr(attrs, end, "id");
            if (val == "x") PASS();
            else FAIL(val.empty() ? "lost" : val.c_str());
        }

        TEST("class after `open`") {
            auto val = getAttr(attrs, end, "class");
            if (val == "c") PASS();
            else FAIL(val.empty() ? "lost" : val.c_str());
        }
    }

    {
        const char* attrs = "> id=\"q\"";  // a stray '>' is stepped over, not looped on
        const char* end = attrs + strlen(attrs);

        TEST("stray '>' before an attribute") {
            auto val = getAttr(attrs, end, "id");
            if (val == "q") PASS();
            else FAIL(val.c_str());
        }
    }

    // === getAttrInt ===
    printf("\ngetAttrInt:\n");

    {
        const char* attrs = " min=\"0\" max=\"100\" font=\"32\">";
        const char* end = attrs + strlen(attrs) - 1;

        TEST("min = 0") {
            int val = getAttrInt(attrs, end, "min");
            if (val == 0) PASS();
            else { char buf[32]; snprintf(buf, sizeof(buf), "got %d", val); FAIL(buf); }
        }

        TEST("max = 100") {
            int val = getAttrInt(attrs, end, "max");
            if (val == 100) PASS();
            else { char buf[32]; snprintf(buf, sizeof(buf), "got %d", val); FAIL(buf); }
        }

        TEST("font = 32") {
            int val = getAttrInt(attrs, end, "font");
            if (val == 32) PASS();
            else { char buf[32]; snprintf(buf, sizeof(buf), "got %d", val); FAIL(buf); }
        }

        TEST("missing attr returns default") {
            int val = getAttrInt(attrs, end, "width", 42);
            if (val == 42) PASS();
            else { char buf[32]; snprintf(buf, sizeof(buf), "got %d", val); FAIL(buf); }
        }
    }

    // === getAttrBool ===
    printf("\ngetAttrBool:\n");

    {
        const char* attrs = " password=\"true\" readonly=\"false\" hidden=\"1\">";
        const char* end = attrs + strlen(attrs) - 1;

        TEST("password = true") {
            if (getAttrBool(attrs, end, "password")) PASS();
            else FAIL("expected true");
        }

        TEST("readonly = false") {
            if (!getAttrBool(attrs, end, "readonly")) PASS();
            else FAIL("expected false");
        }

        TEST("hidden = 1 → true") {
            if (getAttrBool(attrs, end, "hidden")) PASS();
            else FAIL("expected true for '1'");
        }

        TEST("missing attr returns default false") {
            if (!getAttrBool(attrs, end, "checked", false)) PASS();
            else FAIL("expected default false");
        }

        TEST("missing attr returns default true") {
            if (getAttrBool(attrs, end, "checked", true)) PASS();
            else FAIL("expected default true");
        }
    }

    printf("\n");
    if (passed == total) {
        printf("=== ALL %d XML UTILS TESTS PASSED ===\n", total);
        return 0;
    } else {
        printf("=== %d/%d XML UTILS TESTS PASSED ===\n", passed, total);
        return 1;
    }
}
