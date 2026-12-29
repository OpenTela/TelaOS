#include "ui/ui_html_reader.h"
#include "core/http.h"
#include "ui/ui_tag_reader.h"
#include "utils/string_utils.h"

namespace UI::HtmlReader {
namespace {
using Text = std::string_view;
constexpr size_t maxBytes = 64 * 1024;
constexpr size_t maxBlocks = 240;
constexpr size_t maxLinks = 480;

bool skip(Text name) {
    return name == "script" || name == "style" || name == "template" || name == "noscript" ||
           name == "form" || name == "nav" || name == "aside" || name == "footer" || name == "svg";
}

// Keep original entity references. Never copy a source tag or handler into
// the generated markup, even if the original document was malformed.
bool usable(Text value) {
    return !value.empty() && value.find_first_of("\"<>\r\n") == Text::npos;
}

P::String line(Text input, Text url, size_t& links, bool table) {
    P::String result;
    TagReader reader(input);
    StartTag tag;
    bool space = false, linked = false;
    size_t cells = 0;
    const size_t initialLinks = links;
    while (!reader.done() && result.size() < maxBytes) {
        const auto rest = reader.rest();
        const auto plain = rest.substr(0, rest.find('<'));
        for (char c : plain) {
            if (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
                space = !result.empty();
                continue;
            }
            if (space)
                result += ' ';
            space = false;
            result += c;
            if (result.size() >= maxBytes)
                return {};
        }
        reader.skip(plain.size());
        Text closed;
        const auto step = reader.next(tag, &closed);
        if (step != TagReader::Step::Tag) {
            if (linked && (closed == "a" || closed == "A")) {
                result += "</a>";
                linked = false;
            }
            continue;
        }
        const auto& name = tag.name;
        const bool ignore = skip(name) || tag.attrs.has("hidden") || tag.attrs.get("aria-hidden") == "true";
        if (ignore) {
            reader.content(tag);
        } else if (table && (name == "th" || name == "td")) {
            if (cells++)
                result += " · ";
        } else if (name == "br" || name == "li" || name == "p") {
            space = !result.empty();
        } else if (name == "a" && !linked && links < maxLinks) {
            const auto href = tag.attrs.get("href");
            const bool link = usable(href) && href.front() != '#' && Http::valid(Http::resolve(url, href));
            if (!link)
                continue;
            if (space)
                result += ' ';
            space = false;
            result += "<a href=\"" + href + "\">";
            linked = true;
            ++links;
        }
    }
    // Skip single-cell widgets. Count only real start tags, never attribute text.
    if (table && cells < 2) {
        links = initialLinks;
        return {};
    }
    if (linked)
        result += "</a>";
    return result;
}
}  // namespace

P::String article(Text html, Text url, bool russian) {
    TagReader page(html);
    StartTag tag;
    Text content;
    while (!page.done()) {
        if (page.next(tag) != TagReader::Step::Tag)
            continue;
        if (skip(tag.name))
            page.content(tag);
        else if (tag.name == "main" || tag.name == "article") {
            content = page.content(tag);
            break;
        }
    }
    if (content.empty())
        return {};
    TagReader reader(content);
    P::String title, body;
    size_t links = 0, blocks = 0, paragraphs = 0;
    bool clipped = false;
    while (!reader.done()) {
        if (reader.next(tag) != TagReader::Step::Tag)
            continue;
        const auto& name = tag.name;
        if (skip(name) || tag.attrs.has("hidden")) {
            reader.content(tag);
            continue;
        }
        const bool heading = name == "h1" || name == "h2" || name == "h3";
        if (!heading && name != "p" && name != "tr")
            continue;
        const auto inner = reader.content(tag);
        auto text = line(inner, url, links, name == "tr");
        if (text.empty())
            continue;
        if (blocks >= maxBlocks || body.size() + text.size() > maxBytes) {
            clipped = true;
            break;
        }
        if (name == "h1" && title.empty()) {
            size_t noLinks = maxLinks;
            auto plain = line(inner, url, noLinks, false);
            if (plain.size() < 200)
                title = std::move(plain);
        }
        if (name == "p")
            ++paragraphs;
        const auto id = tag.attrs.get("id");
        const auto element = heading ? name : P::String("p");
        body += "<" + element;
        if (id.size() < 128 && usable(id))
            body += " id=\"" + id + "\"";
        body += ">" + text + "</" + element + ">";
        ++blocks;
    }
    if (!paragraphs)
        return {};
    if (clipped)
        body += russian ? "<p>Показана часть статьи.</p>" : "<p>Article shortened.</p>";
    const auto mode = russian ? "Режим чтения" : "Reading view";
    if (title.empty())
        title = mode;
    return "<title>" + title + "</title><style>body{margin:14px;color:#192b40;background:white;"
           "font:18px sans-serif}a{color:#185aba}h1{font-size:28px}h2{font-size:23px}"
           "small{color:#426385}</style><body><small>" + mode + "</small>" + body + "</body>";
}
}  // namespace UI::HtmlReader
