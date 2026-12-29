#include "ui/ui_web_loader.h"
#include "ui/css_media.h"
#include "ui/css_values.h"
#include "ui/ui_html_flow.h"
#include "ui/ui_html_internal.h"
#include "ui/ui_html_reader.h"
#include "ui/ui_jpeg.h"
#include "ui/ui_tag_reader.h"
#include "utils/string_utils.h"
#include <LittleFS.h>
#include <algorithm>

namespace UI::WebView {
namespace {
constexpr size_t maxResources = 24;
constexpr std::string_view spaces = " \t\r\n\f";

} // namespace

std::string_view trimUrl(std::string_view text) {
    const auto first = text.find_first_not_of(spaces);
    if (first == text.npos)
        return {};
    return text.substr(first, text.find_last_not_of(spaces) - first + 1);
}

namespace {
std::string_view candidate(std::string_view& text) {
    const auto comma = text.find(',');
    const auto value = trimUrl(text.substr(0, comma));
    text.remove_prefix(comma == text.npos ? text.size() : comma + 1);
    return value;
}

int slotWidth(std::string_view sizes) {
    while (!sizes.empty()) {
        auto slot = candidate(sizes);
        const auto split = slot.find_last_of(spaces);
        if (split != slot.npos) {
            if (!cssMediaMatches(slot.substr(0, split)))
                continue;
            slot.remove_prefix(split + 1);
        }
        int32_t px;
        if (cssLength(slot, 16, px) && px > 0)
            return px;
    }
    return std::max(1, width());
}
} // namespace

// Both discovery and rendering select for one physical pixel per CSS pixel.
P::String imageSource(const Attrs& attrs) {
    const auto set = attrs.get("srcset");
    auto fallback = attrs.get("src");
    if (set.empty())
        return fallback;
    const int slot = slotWidth(attrs.get("sizes"));
    std::string_view rest(set), chosen;
    float best = 0;
    bool widths = false;
    while (!rest.empty()) {
        auto item = candidate(rest);
        if (item.empty())
            continue;
        const auto split = item.find_first_of(spaces);
        float density = 1;
        if (split != item.npos) {
            auto desc = trimUrl(item.substr(split));
            size_t pos = 0;
            const bool valid = cssNumber(desc, pos, density) && pos + 1 == desc.size() && density > 0;
            if (!valid)
                continue;
            if (desc.back() == 'w') {
                widths = true;
                density /= slot;
            } else if (desc.back() != 'x')
                continue;
        }
        const bool closer = best < 1 ? density > best : density >= 1 && density < best;
        if (closer) {
            chosen = item.substr(0, split);
            best = density;
        }
    }
    if (!widths && best != 1 && !fallback.empty())
        return fallback;
    return chosen.empty() ? fallback : P::String(chosen);
}

P::String pictureSource(std::string_view content) {
    TagReader reader(content);
    StartTag tag;
    while (!reader.done()) {
        if (reader.next(tag) != TagReader::Step::Tag)
            continue;
        if (tag.name == "img")
            return imageSource(tag.attrs);
        if (tag.name != "source")
            continue;
        const auto type = StringUtils::toLowerCopy(tag.attrs.get("type"));
        const bool supported = type.empty() || type == "image/png" || type == "image/svg+xml" ||
                               (type == "image/jpeg" && Jpeg::enabled());
        const auto media = tag.attrs.get("media");
        const bool matches = media.empty() || cssMediaMatches(media);
        if (!supported || !matches)
            continue;
        auto src = imageSource(tag.attrs);
        if (!src.empty())
            return src;
    }
    return {};
}

P::String resourceUrl(std::string_view page, std::string_view href) {
    const auto path = href.substr(0, href.find('#'));
    return path.empty() ? P::String{} : Http::resolve(page, path);
}

const char* ResourceLoader::readFile(const P::String& root, Page& entry) {
    const auto suffix = entry.url.find_first_of("?#");
    const auto file = std::string_view(entry.url).substr(0, suffix);
    const auto path = localPath(root, root, file);
    if (path.empty())
        return "invalid-path";
    const auto dot = path.rfind('.');
    const auto ext = StringUtils::toLowerCopy(path.substr(dot == path.npos ? path.size() : dot));
    if (ext != ".html" && ext != ".htm")
        return "not-html";
    File input = LittleFS.open(path.c_str(), "r");
    if (!input || input.isDirectory())
        return "not-found";
    if (input.size() > maxHtml)
        return "too-large";
    P::String source(input.size(), '\0');
    const auto read = input.readBytes(source.data(), source.size());
    const bool invalid = read != source.size() || source.find('\0') != source.npos;
    if (invalid)
        return "invalid-html";
    P::String url = path.substr(root.size() + 1);
    if (suffix != P::String::npos)
        url += entry.url.substr(suffix);
    entry.url = std::move(url);
    entry.setLoadedHtml(std::move(source));
    return nullptr;
}

bool ResourceLoader::start(const Page& page, const P::String* submission) {
    local = page.local;
    restoringPost = page.isPost() && !submission;
    if (restoringPost) {
        // Scan the saved reply in place. No reference into history survives this call.
        url = page.url;
        discoverResources(page.html());
        return true;
    }
    request = P::create<Http::Request>();
    if (!request)
        return false;
    request->publicOnly = !local;
    request->document = true;
    if (submission)
        return request->start(page.url, "POST", submission->c_str(), false, "form");
    return request->start(page.url, "GET", nullptr, false, nullptr);
}

// Keep source order within each pass. Images must not displace styles or scripts.
void ResourceLoader::discoverResources(std::string_view html) {
    discover(html, Pass::StylesAndScripts);
    discover(html, Pass::Images);
    phase = Phase::Resources;
}

void ResourceLoader::discover(std::string_view html, Pass pass) {
    const bool images = pass == Pass::Images;
    TagReader reader(html);
    StartTag tag;
    const size_t limit = images ? maxReferences : maxResources;
    while (!reader.done() && resources.size() < limit) {
        if (reader.next(tag) != TagReader::Step::Tag)
            continue;
        const bool js = tag.name == "script";
        const bool css = tag.name == "link" && HtmlFlow::linksStylesheet(tag.attrs.get("rel"));
        if (js || tag.name == "style" || tag.name == "svg")
            reader.content(tag);
        const bool picture = tag.name == "picture";
        const bool wanted = images ? tag.name == "img" || picture : css || (js && scripts);
        if (!wanted)
            continue;
        const auto kind = js ? Kind::Script : css ? Kind::Style : Kind::Image;
        auto href = picture ? pictureSource(reader.content(tag)) :
                    images ? imageSource(tag.attrs) : tag.attrs.get(css ? "href" : "src");
        if (href.empty())
            continue;
        auto target = resourceUrl(url, href);
        if (!Http::valid(target))
            continue;
        if (!js && !Http::sameOrigin(url, target))
            continue;
        const auto matching = [&](const Resource& r) { return r.url == target && r.kind == kind; };
        const bool duplicate = std::any_of(resources.begin(), resources.end(), matching);
        if (duplicate)
            continue;
        const auto loading = StringUtils::toLowerCopy(tag.attrs.get("loading"));
        const bool sized = tag.attrs.has("width") || tag.attrs.has("height");
        // On BLE even a single photo can take longer than the document timeout.
        // Paint text and links first, then let the visible slots fetch their images.
        const bool onDemand = Http::slowLink() || (sized && eager >= 8);
        const bool later = loading == "lazy" || (onDemand && loading != "eager");
        const bool defer = images && (later || eager >= maxResources);
        resources.push_back({std::move(target), {}, kind, {}, defer});
        if (!defer)
            ++eager;
    }
}

void ResourceLoader::receiveResource(Resource& item) {
    const bool ok = request->status == 200 && bytes + request->body.size() <= maxHtml;
    if (ok) {
        bytes += request->body.size();
        item.bytes = std::move(request->body);
    } else if (item.kind == Kind::Image && request->status == 200) {
        item.deferred = true;
    } else {
        item.failure = "http";
    }
}

ResourceLoader::Result ResourceLoader::requestNext() {
    while (cursor < resources.size()) {
        auto& current = resources[cursor];
        if (current.kind == Kind::Image && bytes == maxHtml)
            current.deferred = true;
        if (!current.deferred && bytes < maxHtml) {
            request = P::create<Http::Request>();
            const auto& path = current.url;
            const bool lan = localNetwork || (local && Http::sameOrigin(url, path));
            const bool allowed = request && request->fromDocument(url, path, lan);
            const bool ok = allowed && request->start(path, "GET", nullptr, false, nullptr, {}, false);
            if (ok)
                return Result::Pending;
            current.failure = "blocked";
        }
        ++cursor;
    }
    return Result::Ready;
}

bool ResourceLoader::receiveDocument() {
    const bool ok = request->status >= 200 && request->status < 300;
    if (!ok || request->body.find('\0') != P::String::npos)
        return false;
    if (request->body.size() > maxHtml) {
        auto article = HtmlReader::article(request->body, request->url, russian);
        if (article.empty()) {
            tooLarge = true;
            return false;
        }
        request->body = std::move(article);
    }
    url = std::move(request->url);
    local = localNetwork || (local && Http::localAddress(url));
    source = std::move(request->body);
    return true;
}

ResourceLoader::Result ResourceLoader::poll() {
    if (request && !request->poll())
        return Result::Pending;
    if (phase == Phase::Document) {
        if (!receiveDocument())
            return Result::Failed;
        discoverResources(source);
    } else if (request) {
        receiveResource(resources[cursor++]);
    }
    return requestNext();
}

P::String ResourceLoader::error() const {
    if (tooLarge)
        return "too-large";
    return "http-" + P::String(std::to_string(request->status).c_str());
}

void ResourceLoader::finish(Page& page) {
    if (restoringPost)
        return;
    if (!Http::sameOrigin(page.url, url)) {
        page.form.clear();
        page.scroll = 0;
    }
    page.local = local;
    page.url = std::move(url);
    page.setLoadedHtml(std::move(source));
}

} // namespace UI::WebView
