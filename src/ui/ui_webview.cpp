#include "ui/ui_webview.h"

#include "core/core.h"
#include "core/http.h"
#include "core/script_features.h"
#include "hal/display_hal.h"
#include "ui/css_parser.h"
#include "ui/dom.h"
#include "ui/ui_html_flow.h"
#include "ui/ui_html_internal.h"
#include "ui/ui_tag_reader.h"
#include "widgets/widget_common.h"
#include "utils/string_utils.h"
#include <LittleFS.h>
#include <algorithm>
#if TELA_SUPPORT_JS
#include "engines/js/js_engine.h"
#endif

namespace UI::WebView {
namespace {
constexpr size_t maxHistory = 16;
constexpr size_t maxResources = 24;
constexpr size_t maxHtml = 256 * 1024;
constexpr size_t maxUrl = 1024;
constexpr size_t maxMessage = 4096;
constexpr size_t maxQueue = 16;
constexpr size_t maxViews = 4;
Listener listener = nullptr;

struct Control {
    P::String key, type, text;
    int32_t value = 0;
};

struct Page {
    P::String url, html;
    P::Array<Control> form;
    bool inlineHtml = false;
    bool local = false;
    int32_t scroll = 0;
};

enum class Kind { Image, Style, Script };

P::String resourceUrl(std::string_view page, std::string_view href) {
    const auto path = href.substr(0, href.find('#'));
    return path.empty() ? P::String{} : Http::resolve(page, path);
}

struct Resource {
    P::String url, bytes;
    Kind kind;
    lv_image_dsc_t image{};

    bool png() const {
        const auto* p = reinterpret_cast<const uint8_t*>(bytes.data());
        const bool valid = bytes.size() >= 33 && !bytes.compare(0, 8, "\x89PNG\r\n\x1a\n");
        if (!valid)
            return false;
        const auto dimension = [p](size_t i) {
            return (uint32_t(p[i]) << 24) | (p[i + 1] << 16) | (p[i + 2] << 8) | p[i + 3];
        };
        const auto w = dimension(16), h = dimension(20);
        return w && h && w <= 1024 && h <= 1024 && w * h <= 256 * 1024;
    }
};

struct Download {
    P::Ptr<Http::Request> request;
    P::String source, url;
    P::Array<Resource> resources;
    size_t cursor = 0, bytes = 0;

    bool scripts = false, local = false, localNetwork = false;

    // Keep source order within each pass. Images must not displace styles or scripts.
    void discover(bool images) {
        TagReader reader(source);
        StartTag tag;
        while (!reader.done() && resources.size() < maxResources) {
            if (reader.next(tag) != TagReader::Step::Tag)
                continue;
            const bool js = tag.name == "script";
            const bool css = tag.name == "link" && tag.attrs.get("rel") == "stylesheet";
            if (js || tag.name == "style" || tag.name == "svg")
                reader.content(tag);
            const bool wanted = images ? tag.name == "img" : css || (js && scripts);
            if (!wanted)
                continue;
            const auto kind = js ? Kind::Script : css ? Kind::Style : Kind::Image;
            auto href = tag.attrs.get(css ? "href" : "src");
            if (href.empty())
                continue;
            auto target = resourceUrl(url, href);
            if (!Http::valid(target))
                continue;
            if (!js && !Http::sameOrigin(url, target))
                continue;
            const auto matching = [&](const Resource& r) { return r.url == target && r.kind == kind; };
            const bool duplicate = std::any_of(resources.begin(), resources.end(), matching);
            if (!duplicate)
                resources.push_back({std::move(target), {}, kind});
        }
    }

    bool finished() {
        if (!request->poll())
            return false;
        if (url.empty()) {
            const bool ok = request->status >= 200 && request->status < 300;
            if (!ok || request->body.find('\0') != P::String::npos)
                return true;
            url = std::move(request->url);
            local = localNetwork || (local && Http::localAddress(url));
            source = std::move(request->body);
            discover(false);
            discover(true);
        } else {
            auto& item = resources[cursor++];
            const bool ok = request->status == 200 && bytes + request->body.size() <= maxHtml;
            if (ok) {
                bytes += request->body.size();
                item.bytes = std::move(request->body);
            }
        }
        while (cursor < resources.size() && bytes < maxHtml) {
            request = P::create<Http::Request>();
            const auto& path = resources[cursor].url;
            const bool lan = localNetwork || (local && Http::sameOrigin(url, path));
            const bool allowed = request && request->fromDocument(url, path, lan);
            const bool ok = allowed && request->start(path, "GET", nullptr, false, nullptr, {}, false);
            if (ok)
                return false;
            ++cursor;
        }
        return true;
    }
};

struct Document {
    P::Array<Resource> resources;
    ~Document() {
#ifndef LVGL_MOCK_ENABLED
        for (auto& item : resources) {
            if (item.image.data)
                lv_image_cache_drop(&item.image);
        }
#endif
    }
    explicit Document(lv_obj_t* frame) {
        app.viewport = frame;
        app.sheet = &sheet;
        app.documentTree = Dom::createTree();
        app.setHtmlDocument(true);
    }
    Css sheet;
    DynamicApp app;
    Store state{"WebView"};
#if TELA_SUPPORT_JS
    P::Ptr<JsEngine> engine;
#endif
};

struct Notice {
    const char* type;
    P::String value;
};
}  // namespace

struct View {
    lv_obj_t* frame = nullptr;
    lv_obj_t* page = nullptr;
    P::String id, root, error;
    P::Ptr<Document> document;
    P::Array<Page> history;
    size_t index = 0;
    bool network = false;
    bool remoteScripts = false, localNetwork = false;
    P::String bridgeOrigin, lang;
    P::Ptr<Download> download;
    bool scripts = true;
    bool running = false;
    Command pending = Command::Stop;
    Page next;
    P::Array<Notice> notices;
    P::Array<P::String> incoming;

    bool canMessage() const {
        if (history.empty() || !Http::valid(history[index].url))
            return true;
        return Http::sameOrigin(bridgeOrigin, history[index].url);
    }

    void notify(const char* type, const P::String& value) {
        if (notices.size() < maxQueue)
            notices.push_back({type, value});
    }
    void fail(const char* reason) {
        error = reason;
        notify("error", error);
    }
    bool queue(Command action, std::string_view value);
    void remember();
    void navigate();
    void render(const Page& entry, const P::String& html);
    void process();
};

namespace {
using Views = P::Array<P::Ptr<View>>;
// The simulator can destroy the last screen after other static destructors.
Views* views = nullptr;
#ifdef TELAOS_SIM
Views* suspended = nullptr;
#endif

View* byFrame(lv_obj_t* frame) {
    if (views && frame) {
        for (auto& view : *views) {
            if (view->frame == frame)
                return view.get();
        }
    }
    return nullptr;
}

View* byObject(lv_obj_t* obj) {
    if (!views)
        return nullptr;
    for (; obj; obj = lv_obj_get_parent(obj)) {
        if (auto* view = byFrame(obj))
            return view;
    }
    return nullptr;
}

View* byId(std::string_view id) {
    if (views && !id.empty()) {
        for (auto& view : *views) {
            if (view->frame && view->id == id)
                return view.get();
        }
    }
    return nullptr;
}

void deleted(lv_event_t* e) {
    // LVGL sends DELETE before deleting children. Keep their resources until
    // the whole subtree is gone, including while resetting the outer app.
    auto* view = static_cast<View*>(lv_event_get_user_data(e));
    view->frame = nullptr;
}

void anchor(std::string_view fragment) {
    auto* target = Dom::objectOf(Dom::getElementById(fragment));
    if (target)
        lv_obj_scroll_to_view(target, LV_ANIM_OFF);
}

bool external(std::string_view url) {
    return url.substr(0, 7) == "http://" || url.substr(0, 8) == "https://";
}

}  // namespace

Scope::Scope(lv_event_t* event)
    : Scope(byObject(static_cast<lv_obj_t*>(lv_event_get_current_target(event)))) {}

Scope::Scope(View* view) : previous(g_core.activeApp), store(g_core.activeStore) {
    auto* doc = view ? view->document.get() : nullptr;
    g_core.activeApp = doc ? &doc->app : &g_core.m_app;
    g_core.activeStore = doc ? &doc->state : &g_core.m_store;
}

Scope::~Scope() {
    g_core.activeApp = previous;
    g_core.activeStore = store;
}

int width() {
    auto* frame = g_core.app().viewport;
    return frame ? lv_obj_get_content_width(frame) : display_get_width();
}

int height() {
    auto* frame = g_core.app().viewport;
    return frame ? lv_obj_get_content_height(frame) : display_get_height();
}

bool View::queue(Command action, std::string_view value) {
    if (value.find('\0') != value.npos)
        return false;
    switch (action) {
        case Command::Back:
            if (!index)
                return false;
            break;
        case Command::Forward:
            if (index + 1 >= history.size())
                return false;
            break;
        case Command::Reload:
            if (history.empty())
                return false;
            break;
        case Command::Load:
            if (value.empty() || value.size() > maxUrl)
                return false;
            break;
        case Command::Html:
            if (value.size() > maxHtml)
                return false;
            break;
        case Command::Post:
            if (!running || !canMessage() || incoming.size() >= maxQueue)
                return false;
            if (value.size() > maxMessage)
                return false;
            incoming.emplace_back(value);
            return true;
        case Command::Stop:
            break;
    }
    download.reset();
    next = {};
    if (action == Command::Html) {
        next.inlineHtml = true;
        next.html = P::String(value);
        next.url = "about:blank";
    } else if (action == Command::Load) {
        next.url = P::String(value);
        next.local = localNetwork || Http::localAddress(value);
    }
    pending = action;
    return true;
}

bool isFrame(lv_obj_t* object) { return byFrame(object) != nullptr; }
bool present() { return views && !views->empty(); }

void attribute(lv_obj_t* object, std::string_view name, std::string_view value) {
    if (auto* view = byFrame(object)) {
        if (name == "id")
            view->id = P::String(value);
        else if (name == "srcdoc")
            view->queue(Command::Html, value);
        else if (name == "src" && !value.empty())
            view->queue(Command::Load, value);
        else if (name == "src")
            view->queue(Command::Html, {});
    }
}

bool request(std::string_view id, Command command, std::string_view value) {
    auto* view = byId(id);
    return view && view->queue(command, value);
}

bool info(std::string_view id, Info& out) {
    auto* view = byId(id);
    if (!view)
        return false;
    out.url = view->history.empty() ? "" : view->history[view->index].url;
    out.title = view->document ? view->document->app.documentTitle : "";
    out.error = view->error;
    out.back = view->index > 0;
    out.forward = view->index + 1 < view->history.size();
    out.loading = view->pending != Command::Stop;
    out.javascript = view->running;
    return true;
}

void setListener(Listener callback) { listener = callback; }

bool localAllowed(std::string_view url) {
    auto* view = byFrame(g_core.app().viewport);
    if (!view || view->history.empty())
        return false;
    const auto& page = view->history[view->index];
    return view->localNetwork || (page.local && Http::sameOrigin(page.url, url));
}

P::String language() {
    auto* view = byFrame(g_core.app().viewport);
    return view && !view->lang.empty() ? view->lang : P::String("en");
}

bool bridgeAllowed() {
    auto* view = byFrame(g_core.app().viewport);
    return view && view->canMessage();
}

bool message(std::string_view data) {
    auto* view = byFrame(g_core.app().viewport);
    if (!view || !view->canMessage() || data.size() > maxMessage)
        return false;
    if (view->notices.size() >= maxQueue)
        return false;
    view->notify("message", P::String(data));
    return true;
}

bool navigate(Command command) {
    auto* view = byFrame(g_core.app().viewport);
    return view && view->queue(command, {});
}

P::String location() {
    auto* view = byFrame(g_core.app().viewport);
    if (!view || view->history.empty())
        return {};
    return view->history[view->index].url;
}

bool remote() {
    auto* view = byFrame(g_core.app().viewport);
    return view && !view->history.empty() && external(view->history[view->index].url);
}

static Resource* findResource(std::string_view href, Kind kind) {
    auto* view = byFrame(g_core.app().viewport);
    if (!view || !view->document || view->history.empty())
        return nullptr;
    auto& resources = view->document->resources;
    if (resources.empty())
        return nullptr;
    const auto url = resourceUrl(view->history[view->index].url, href);
    for (auto& item : resources) {
        if (item.kind == kind && item.url == url)
            return &item;
    }
    return nullptr;
}

static const P::String* resource(std::string_view href, Kind kind) {
    auto* item = findResource(href, kind);
    return item ? &item->bytes : nullptr;
}

const P::String* stylesheet(std::string_view href) { return resource(href, Kind::Style); }
const P::String* script(std::string_view href) { return resource(href, Kind::Script); }

const P::String* imageBytes(std::string_view href) { return resource(href, Kind::Image); }

const lv_image_dsc_t* image(std::string_view href) {
#ifndef LVGL_MOCK_ENABLED
    auto* item = findResource(href, Kind::Image);
    if (item && item->png()) {
        item->image.header.magic = LV_IMAGE_HEADER_MAGIC;
        item->image.header.cf = LV_COLOR_FORMAT_RAW_ALPHA;
        item->image.data = reinterpret_cast<const uint8_t*>(item->bytes.data());
        item->image.data_size = item->bytes.size();
        return &item->image;
    }
#endif
    return nullptr;
}

bool follow(std::string_view href) {
    auto* view = byFrame(g_core.app().viewport);
    if (!view || href.empty() || href.size() > maxUrl)
        return false;
    if (href.front() == '#') {
        anchor(href.substr(1));
        return true;
    }
    if (remote() || (view->network && external(href))) {
        const auto address = Http::resolve(location(), href);
        const bool local = localAllowed(address);
        const bool ok = Http::valid(address) && view->queue(Command::Load, address);
        if (ok)
            view->next.local = local;
        return ok;
    }
    if (external(href)) {
        view->notify("link", P::String(href));
        return true;
    }
    const auto path = resolve_resource_path(P::String(href));
    if (path.empty()) {
        view->fail("invalid-path");
        return false;
    }
    P::String url = path.substr(view->root.size() + 1);
    const auto tail = href.find_first_of("?#");
    if (tail != href.npos)
        url += P::String(href.substr(tail));
    return view->queue(Command::Load, url);
}

// Match fields by id or name plus occurrence. Never carry passwords across
// a navigation, even if a page reuses the element id for a plain text field.
static void formState(P::Array<Control>& form, bool restore) {
    P::Array<Dom::Node> fields;
    Dom::querySelectorAll(0, "input,textarea,select", fields);
    size_t bytes = 0;
    P::Array<bool> used(form.size());
    for (auto node : fields) {
        auto* obj = Dom::objectOf(node);
        if (!obj)
            continue;
        Control field;
        Dom::getAttribute(node, "type", field.type);
        StringUtils::toLower(field.type);
        P::String autoComplete;
        Dom::getAttribute(node, "autocomplete", autoComplete);
        StringUtils::toLower(autoComplete);
        if (field.type == "password" || autoComplete == "off")
            continue;
        if (!Dom::getAttribute(node, "id", field.key))
            Dom::getAttribute(node, "name", field.key);
        field.type += Dom::tagName(node);
        if (restore) {
            size_t i = 0;
            for (; i < form.size(); ++i) {
                const bool match = field.key == form[i].key && field.type == form[i].type;
                if (!used[i] && match)
                    break;
            }
            if (i == form.size())
                continue;
            used[i] = true;
            const auto& saved = form[i];
            if (lv_obj_check_type(obj, &lv_textarea_class))
                lv_textarea_set_text(obj, saved.text.c_str());
            else if (lv_obj_check_type(obj, &lv_dropdown_class))
                lv_dropdown_set_selected(obj, saved.value);
            else if (lv_obj_check_type(obj, &lv_slider_class))
                lv_slider_set_value(obj, saved.value, LV_ANIM_OFF);
            else
                HtmlFlow::setChecked(obj, saved.value != 0);
            continue;
        }
        if (lv_obj_check_type(obj, &lv_textarea_class)) {
            const std::string_view text(lv_textarea_get_text(obj));
            if (text.size() > 4096)
                continue;
            field.text = P::String(text);
        } else if (lv_obj_check_type(obj, &lv_dropdown_class)) {
            field.value = lv_dropdown_get_selected(obj);
        } else if (lv_obj_check_type(obj, &lv_slider_class)) {
            field.value = lv_slider_get_value(obj);
        } else {
            field.value = lv_obj_has_state(obj, LV_STATE_CHECKED);
        }
        bytes += field.key.size() + field.type.size() + field.text.size();
        if (form.size() >= 32 || bytes > 8192)
            break;
        form.push_back(std::move(field));
    }
}

void View::remember() {
    if (!page || !document || history.empty())
        return;
    Scope scope(this);
    auto& entry = history[index];
    entry.scroll = lv_obj_get_scroll_y(page);
    entry.form.clear();
    formState(entry.form, false);
}

void View::render(const Page& entry, const P::String& html) {
    // Delete objects before their strings, callbacks, CSS and VM.
    lv_obj_clean(frame);
    page = nullptr;
    incoming.clear();
    document.reset();
    running = false;
    document = P::create<Document>(frame);
    if (!document || !document->app.documentTree) {
        document.reset();
        fail("out-of-memory");
        return;
    }
    Scope scope(this);
    auto& app = document->app;
    app.resourceRoot = root;
    app.scriptsAllowed = scripts && (!external(entry.url) || remoteScripts);
    if (download)
        document->resources = std::move(download->resources);
    auto directory = root;
    const auto file = entry.url.substr(0, entry.url.find_first_of("?#"));
    const auto slash = file.rfind('/');
    if (slash != file.npos)
        directory += "/" + file.substr(0, slash);
    app.setAppPath(directory);
    page = lv_obj_create(frame);
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, lv_pct(100), lv_pct(100));
    lv_obj_update_layout(frame);
    Dom::begin();
    HtmlFlow::renderDocument(html.c_str(), page);
    Dom::end();
    app.applyZIndex();
    if (!entry.form.empty()) {
        app.beginBinding();
        formState(history[index].form, true);
        app.endBinding();
    }
#if TELA_SUPPORT_JS
    if (app.documentHandlers || !app.documentScripts.empty()) {
        document->engine = P::create<JsEngine>();
        if (!document->engine || !document->engine->init()) {
            document->engine.reset();
            fail("javascript-init");
            return;
        }
        running = true;
        app.documentScripts = {};
    }
#endif
    lv_obj_update_layout(page);
    const auto hash = entry.url.find('#');
    if (entry.scroll)
        lv_obj_scroll_to_y(page, entry.scroll, LV_ANIM_OFF);
    else if (hash != entry.url.npos)
        anchor(std::string_view(entry.url).substr(hash + 1));
    notify("load", entry.url);
}

void View::navigate() {
    const auto action = pending;
    pending = Command::Stop;
    error.clear();
    auto target = index;
    if (action == Command::Back)
        --target;
    else if (action == Command::Forward)
        ++target;
    const bool push = action == Command::Load || action == Command::Html;
    Page& entry = push ? next : history[target];
    P::String source;
    if (external(entry.url)) {
        if (!network) {
            notify("link", entry.url);
            return;
        }
        if (!download) {
            download = P::create<Download>();
            if (download) {
                download->scripts = remoteScripts;
                download->local = entry.local;
                download->localNetwork = localNetwork;
                download->request = P::create<Http::Request>();
                if (download->request)
                    download->request->publicOnly = !entry.local;
            }
            const bool ready = download && download->request;
            if (!ready || !download->request->start(entry.url)) {
                download.reset();
                fail("network-unavailable");
                return;
            }
            notify("loadstart", entry.url);
        }
        if (!download->finished()) {
            pending = action;
            return;
        }
        if (download->url.empty()) {
            error = "http-" + P::String(std::to_string(download->request->status).c_str());
            notify("error", error);
            download.reset();
            return;
        }
        if (!Http::sameOrigin(entry.url, download->url)) {
            entry.form.clear();
            entry.scroll = 0;
        }
        entry.local = download->local;
        entry.url = download->url;
        source = std::move(download->source);
    } else if (!entry.inlineHtml) {
        const auto suffix = entry.url.find_first_of("?#");
        const auto file = std::string_view(entry.url).substr(0, suffix);
        const auto path = localPath(root, root, file);
        if (path.empty()) {
            fail("invalid-path");
            return;
        }
        const auto dot = path.rfind('.');
        const auto ext = StringUtils::toLowerCopy(path.substr(dot == path.npos ? path.size() : dot));
        if (ext != ".html" && ext != ".htm") {
            fail("not-html");
            return;
        }
        File input = LittleFS.open(path.c_str(), "r");
        if (!input || input.isDirectory()) {
            fail("not-found");
            return;
        }
        if (input.size() > maxHtml) {
            fail("too-large");
            return;
        }
        source.resize(input.size());
        const auto read = input.readBytes(source.data(), source.size());
        if (read != source.size() || source.find('\0') != source.npos) {
            fail("invalid-html");
            return;
        }
        P::String url = path.substr(root.size() + 1);
        if (suffix != P::String::npos)
            url += entry.url.substr(suffix);
        entry.url = std::move(url);
    }
    remember();
    if (push) {
        history.resize(index + (history.empty() ? 0 : 1));
        history.push_back(std::move(next));
        // Bound both the number of entries and the bytes retained for Lua HTML.
        size_t bytes = 0;
        size_t keep = history.size();
        while (keep && history.size() - keep < maxHistory) {
            bytes += history[keep - 1].html.size();
            if (bytes > maxHtml)
                break;
            --keep;
        }
        history.erase(history.begin(), history.begin() + keep);
        target = history.size() - 1;
    }
    index = target;
    auto& current = history[index];
    render(current, current.inlineHtml ? current.html : source);
    download.reset();
}

void View::process() {
    if (pending != Command::Stop && notices.empty())
        navigate();
#if TELA_SUPPORT_JS
    if (running && document->engine->due()) {
        Scope scope(this);
        document->engine->tick();
    }
    if (running && !incoming.empty()) {
        Scope scope(this);
        document->engine->post(incoming.front());
        incoming.erase(incoming.begin());
    }
#endif
    // A listener can issue another navigation. Process it on the next loop.
    if (!notices.empty()) {
        auto event = std::move(notices.front());
        notices.erase(notices.begin());
        if (listener)
            listener(id.c_str(), event.type, event.value);
    }
}

void process() {
#if TELA_SUPPORT_JS
    auto* engine = g_core.app().jsEngine;
    if (engine && engine->due()) {
        display_lock();
        engine->tick();
        display_unlock();
    }
#endif
    if (!views)
        return;
    for (size_t i = 0; i < views->size();) {
        auto& view = *(*views)[i];
        if (!view.frame) {
            views->erase(views->begin() + i);
            continue;
        }
        bool busy = view.pending != Command::Stop || !view.incoming.empty() || !view.notices.empty();
#if TELA_SUPPORT_JS
        busy |= view.running && view.document->engine->due();
#endif
        if (busy) {
            display_lock();
            view.process();
            display_unlock();
        }
        ++i;
    }
}

void clear() {
    P::Ptr<Views> release(views);
    views = nullptr;
}

void create(const Attrs& attrs, lv_obj_t* parent) {
    if (g_core.app().isHtmlDocument())
        return;
    if (!views)
        views = P::create<Views>().release();
    if (!views || views->size() >= maxViews)
        return;
    auto view = P::create<View>();
    if (!view)
        return;
    view->id = attrs.get("id");
    if (byId(view->id))
        return;
    view->root = g_core.app().appPath() + "/resources";
    view->lang = attrs.get("lang");
    view->network = attrs.get("network") == "true";
    view->localNetwork = attrs.get("local-network") == "true";
    const auto js = attrs.get("javascript");
    view->scripts = js != "false" && js != "0";
    view->remoteScripts = ScriptFeatures::javascript && (js == "true" || js == "1");
    view->bridgeOrigin = attrs.get("bridge-origin");
    const auto allowed = Http::origin(view->bridgeOrigin);
    if (allowed != view->bridgeOrigin)
        view->bridgeOrigin.clear();
    auto* frame = lv_obj_create(parent);
    view->frame = frame;
    lv_obj_remove_style_all(frame);
    lv_obj_clear_flag(frame, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(frame, lv_pct(100), lv_pct(100));
    Widget{frame}.applyCss("webview", view->id.c_str(), attrs.get("class").c_str(), attrs.text());
    if (attrs.has("w"))
        lv_obj_set_width(frame, parse_size(attrs.get("w").c_str()));
    if (attrs.has("h"))
        lv_obj_set_height(frame, parse_size(attrs.get("h").c_str()));
    if (attrs.has("x") || attrs.has("y")) {
        const int x = parse_coord_w(attrs.get("x").c_str(), parent);
        const int y = parse_coord_h(attrs.get("y").c_str(), parent);
        lv_obj_set_pos(frame, x, y);
    }
    ElementDesc element;
    element.id = view->id.c_str();
    element.obj = frame;
    g_core.app().addElement(element);
    lv_obj_add_event_cb(frame, deleted, LV_EVENT_DELETE, view.get());
    if (attrs.has("hidden"))
        lv_obj_add_flag(frame, LV_OBJ_FLAG_HIDDEN);
    if (attrs.has("srcdoc")) {
        const auto html = StringUtils::decodeEntities(attrs.get("srcdoc"));
        if (!view->queue(Command::Html, html))
            view->fail("too-large");
    } else if (attrs.has("src")) {
        if (!view->queue(Command::Load, attrs.get("src")))
            view->fail("invalid-path");
    }
    views->push_back(std::move(view));
}

#ifdef TELAOS_SIM
void beginRelayout() {
    if (!views)
        return;
    for (auto& view : *views) {
        if (view->frame)
            view->remember();
    }
    suspended = views;
    views = nullptr;
}

void endRelayout() {
    P::Ptr<Views> previous(suspended);
    suspended = nullptr;
    if (!views || !previous)
        return;
    for (auto& view : *views) {
        for (auto& old : *previous) {
            if (view->id.empty() || view->id != old->id)
                continue;
            // Let the host restore its layout before the document reads the new viewport.
            view->notify("resize", {});
            view->history = std::move(old->history);
            view->index = old->index;
            if (old->pending != Command::Stop) {
                view->next = std::move(old->next);
                view->pending = old->pending;
            } else if (!view->history.empty()) {
                view->queue(Command::Reload, {});
            }
            break;
        }
    }
}

void appendInputs(lv_obj_t* frame, P::Array<lv_obj_t*>& fields) {
    auto* view = byFrame(frame);
    if (!view || !view->document)
        return;
    for (auto& element : view->document->app.elements) {
        auto* field = element->obj();
        if (field && lv_obj_check_type(field, &lv_textarea_class))
            fields.push_back(field);
    }
}

lv_obj_t* find(std::string_view id, std::string_view element) {
    auto* view = byId(id);
    if (!view || !view->document)
        return nullptr;
    Scope scope(view);
    return Dom::objectOf(Dom::getElementById(element));
}
#endif

}  // namespace UI::WebView
