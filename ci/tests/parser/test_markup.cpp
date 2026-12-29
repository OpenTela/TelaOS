// BAX metadata, UI tokens and standalone HTML must agree on tag boundaries.
#include "ui/html_parser.h"
#include "ui/ui_tag_reader.h"
#include "ui/xml_utils.h"
#include <cstdio>

namespace {
using UI::Parser;
using Text = std::string_view;
using namespace UI::XmlUtils;

bool headers() {
    constexpr Text app = R"(<app readonly title="A > B">
        <templates><Row><label>{item}</label></Row></templates>
        <ui default="/main"><page id="main"><div data='</ui>'>
          <label>First</label><!-- </ui> --><label>Second</label>
        </div></page></ui>
        <state><string name="a" default="a > b"/></state>
        <script>if a < b then print("</app>") end</script>
        <style>.x { color: red }</style></app>)";
    const auto full = Parser::parse(app);
    const auto header = Parser::parseHeader(app);
    const auto* a = full.find("app");
    const auto* b = header.find("app");
    if (!a || !b || a->children.size() != b->children.size())
        return false;
    for (size_t i = 0; i < a->children.size(); ++i) {
        const auto& x = a->children[i];
        const auto& y = b->children[i];
        if (x.tag != y.tag || x.attrs != y.attrs || x.text != y.text)
            return false;
    }
    const auto* ui = b->find("ui");
    const auto* state = b->find("state");
    const auto* script = b->find("script");
    const auto* templates = b->find("templates");
    return b->getBool("readonly") && b->get("title") == "A > B" && ui && ui->children.empty() &&
           ui->get("default") == "/main" && a->find("ui")->find("page") &&
           templates && templates->children.empty() && state && state->find("string") &&
           state->find("string")->get("default") == "a > b" && script &&
           script->text == R"(if a < b then print("</app>") end)" && b->find("style");
}

bool sections() {
    constexpr Text doc = R"(<!-- <ui>bad</ui> --><script>let s = "<ui>x</ui>";</SCRIPT >
        <uid>bad</uid><ui data=">"><ui>x</ui><div title='</ui>'>OK</div></ui>)";
    const auto ui = Parser::extractSection(doc, "ui");
    return ui == "<ui>x</ui><div title='</ui>'>OK</div>" &&
           Parser::extractSection(doc, "unknown").empty();
}

bool closing() {
    constexpr Text input = R"(x</scripted><</sCrIpT data="a>b">tail)";
    size_t after = 0;
    const auto pos = closingTag(input, 0, "script", false, &after);
    if (pos == Text::npos || input.substr(after) != "tail")
        return false;
    UI::TagReader reader("<a href='/x'>x</A >tail");
    UI::StartTag t;
    Text closed;
    return reader.next(t, &closed) == UI::TagReader::Step::Tag && closed.empty() &&
           reader.next(t, &closed) == UI::TagReader::Step::Skip && closed == "A" && reader.rest() == "tail";
}

bool declarations() {
    const auto style = UI::StyleParser::parseToMap(";;bad; color: red; content: 'a;b'; width:10px");
    return style.size() == 3 && style.at("color") == "red" &&
           style.at("content") == "'a;b'" && style.at("width") == "10px";
}

bool attributeNames() {
    constexpr Text raw = R"( title="src=decoy" data-src="wrong" SrC="Icons/Logo.PNG" src="second" DISABLED)";
    const UI::Attrs attrs(raw);
    for (const char* key : {"src", "SRC", "sRc"}) {
        if (!attrs.has(key) || attrs.get(key) != "Icons/Logo.PNG")
            return false;
    }
    const bool disabled = hasAttr(attrs.begin(), attrs.end(), "disabled");
    if (!disabled || !attrs.get("rc").empty())
        return false;
    constexpr Text markup = R"(<app ID="CalcOne" id="second" X=10 ZOOM="1.5" ReadOnly/>)";
    const auto tree = Parser::parseHeader(markup);
    const auto* app = tree.find("app");
    return app && app->has("Id") && app->get("ID") == "CalcOne" && app->getInt("x") == 10 &&
           app->getFloat("ZoOm") == 1.5f && app->getBool("READONLY");
}

bool fastPath() {
    // Both paths must agree on every prefix, including partial end tags.
    constexpr Text body = R"(abc<span id='1 > 0'>one</span><Div/><div><DIV >Y</div></div></DIV >end)";
    for (size_t n = 0; n <= body.size(); ++n) {
        const auto text = body.substr(0, n);
        for (auto tag : {"span", "div", "a", "missing"}) {
            for (bool nested : {false, true}) {
                size_t a, b;
                const auto full = closingTag(text, 0, tag, nested, &a);
                const auto fast = closingTag(text, 0, tag, nested, &b, LessThan::TagsOnly);
                if (full != fast || a != b)
                    return false;
            }
        }
    }
    return true;
}
}  // namespace

int main() {
    const bool header = headers(), section = sections(), close = closing(), style = declarations();
    const bool fast = fastPath();
    if (!attributeNames()) {
        std::puts("inconsistent attribute lookup");
        return 1;
    }
    std::printf("header %d, sections %d, close %d, declarations %d, fast %d\n", header, section, close, style, fast);
    return header && section && close && style && fast ? 0 : 1;
}
