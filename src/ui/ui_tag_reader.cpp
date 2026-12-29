/**
 * ui_tag_reader.cpp — see ui_tag_reader.h.
 *
 * The reading rules are the page walker's, unchanged: same tag names, same end-tag search,
 * same void and implied-end rules (those come from the HTML flow layer, ui_html_flow.h).
 */
#include "ui/ui_tag_reader.h"

#include "ui/ui_html_flow.h"
#include "ui/ui_types.h"
#include "ui/xml_utils.h"

namespace UI {
namespace {

struct NamedTag {
    std::string_view name;
    TagId id;
};

const NamedTag kTags[] = {
    {Tag::Element::Label, TagId::Label},       {Tag::Element::Button, TagId::Button},
    {Tag::Element::Switch, TagId::Switch},     {Tag::Element::Slider, TagId::Slider},
    {Tag::Element::Input, TagId::Input},       {Tag::Element::Canvas, TagId::Canvas},
    {Tag::Element::Image, TagId::Image},       {Tag::Element::Markdown, TagId::Markdown},
    {Tag::Element::WebView, TagId::WebView},
    {Tag::Element::Qr, TagId::Qr},             {Tag::Element::Tabs, TagId::Tabs},
    {Tag::Element::Select, TagId::Select},     {Tag::Element::List, TagId::List},
    {Tag::Element::Div, TagId::Div},           {Tag::Element::Table, TagId::Table},
    {Tag::Element::Tr, TagId::Tr},             {Tag::Element::Td, TagId::Td},
    {Tag::Layout::Page, TagId::Page},          {Tag::Element::Tab, TagId::Tab},
};

}  // namespace

TagId tagId(std::string_view name) {
    for (const NamedTag& t : kTags) {
        if (t.name == name) return t.id;
    }
    return TagId::Other;
}

P::String Attrs::get(const char* name) const { return XmlUtils::getAttr(begin(), end(), name); }

bool Attrs::next(size_t& pos, std::string_view& name, std::string_view& value) const {
    XmlUtils::Attribute attr;
    if (!XmlUtils::nextAttribute(text_, pos, attr))
        return false;
    name = attr.name;
    value = attr.value;
    return true;
}

bool Attrs::has(std::string_view name) const {
    XmlUtils::Attribute attr;
    return XmlUtils::AttributeReader(text_).find(name, attr);
}

TagReader::Step TagReader::next(StartTag& tag, std::string_view* closed) {
    const auto token = reader.next();
    if (closed)
        *closed = token.kind == XmlUtils::Markup::Close ? token.name : std::string_view{};
    if (token.kind == XmlUtils::Markup::End)
        return Step::End;
    if (token.kind != XmlUtils::Markup::Open)
        return Step::Skip;
    tag.name.clear();
    for (char c : token.name.substr(0, kMaxName))
        tag.name += XmlUtils::lowerAscii(c);
    tag.id = tagId(tag.name);
    tag.attrs = Attrs(token.attrs);
    return Step::Tag;
}

std::string_view TagReader::content(const StartTag& tag) {
    const char* const name = tag.name.c_str();
    // HTML void elements (<br>, <hr>, <img>, <input type=...>) have no end tag; TelaOS <input>
    // without type= keeps its own rule
    const bool htmlVoid = HtmlFlow::isVoid(name) &&
                          (tag.id != TagId::Input || HtmlFlow::isHtmlInput(tag.attrs.begin(), tag.attrs.end()));
    if (tag.attrs.selfClosing() || htmlVoid) return {};

    // <div> and HTML containers nest: their end tag is found counting the inner ones
    // Cells may contain another table, including its own rows and cells.
    const bool tablePart = tag.id == TagId::Table || tag.id == TagId::Tr || tag.id == TagId::Td;
    const bool container = tag.id == TagId::Div || tablePart || HtmlFlow::isNestable(name);
    // An implied sibling (<td>1<td>2) can come before a later explicit </td>.
    const char* implied = nullptr;
    if (HtmlFlow::hasOptionalEnd(name)) {
        const auto tail = rest();
        implied = HtmlFlow::impliedEnd(name, tail.data(), tail.data() + tail.size());
    }
    return reader.readContent(tag.name, container, implied).value_or(std::string_view{});
}

}  // namespace UI
