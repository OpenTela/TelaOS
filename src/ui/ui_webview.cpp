#include "ui/ui_webview.h"
#include "ui/ui_web_loader.h"
#include "ui/ui_web_zoom.h"
#include "ui/ui_jpeg.h"
#include "ui/ui_svg.h"
#include "utils/log_config.h"

#include "core/core.h"
#include "core/http.h"
#include "core/script_features.h"
#include "hal/display_hal.h"
#include "ui/css_parser.h"
#include "ui/dom.h"
#include "ui/ui_html_flow.h"
#include "ui/ui_html_form.h"
#include "ui/ui_html_internal.h"
#include "ui/ui_tag_reader.h"
#include "widgets/widget_common.h"
#include "utils/string_utils.h"
#include "utils/font.h"
#ifndef LVGL_MOCK_ENABLED
#include "src/misc/lv_text_private.h"
#endif
#include <algorithm>
#if TELA_SUPPORT_JS
#include "engines/js/js_engine.h"
#endif

namespace UI::WebView {
namespace {
#ifdef TELAOS_SIM
static const char* TAG = "WebView";
#endif
constexpr size_t maxUrl = 1024;
constexpr size_t maxMessage = 4096;
constexpr size_t maxQueue = 16;
constexpr size_t maxViews = 4;
Listener listener = nullptr;

struct ImageSlot {
    Resource* resource;
    lv_obj_t* box;
    int32_t w, h;
    P::String alt;
    Svg::ImageStyle fit;
    bool drawn = false;

    static void removed(lv_event_t* event) {
        static_cast<ImageSlot*>(lv_event_get_user_data(event))->box = nullptr;
    }
};

struct Document {
    // Resources never move after discovery. Slots die with the document, after LVGL.
    P::Array<Resource> resources;
    P::Array<P::Ptr<ImageSlot>> slots;

    void configure(const P::String& root, const P::String& url, bool allowScripts);
    void build(const Page& entry, lv_obj_t* page, bool glyphFallback);
    bool startScripts();
    bool scriptsRunning() const {
#if TELA_SUPPORT_JS
        return engine != nullptr;
#else
        return false;
#endif
    }

    bool enqueueMessage(std::string_view message);
    bool scriptsDue() const;
    void processScripts();

    void cancelImageTransfer(bool stop) {
        transfer.reset();
        active = nullptr;
        stopped = stop;
    }
    void updateImages(const Page& page, const PageZoom& zoom);
    bool imagesDue() const {
#ifndef LVGL_MOCK_ENABLED
        return !stopped && !slots.empty() && (transfer || lv_tick_elaps(checked) >= 50);
#else
        return false;
#endif
    }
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

private:
    P::Ptr<Http::Request> transfer;
    Resource* active = nullptr;
    uint32_t checked = 0;
    bool stopped = false;
#if TELA_SUPPORT_JS
    P::Array<P::String> incoming;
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
    NavigationHistory history;
    PageZoom zoom;
    bool network = false;
    bool remoteScripts = false, localNetwork = false;
    P::String bridgeOrigin, lang;
    P::Ptr<ResourceLoader> loader;
    bool scripts = true;
    bool glyphFallback = true;
    Command pending = Command::Stop;
    Page next;
    P::String postBody;
    P::Array<Notice> notices;
    bool scrollEvents = false;
    int lastTop = 0, motion = 0, direction = 0;
    void scrolled(int before, int now);
    static void onScroll(lv_event_t* event);

    bool canMessage() const {
        if (history.empty() || !Http::valid(history.current().url))
            return true;
        return Http::sameOrigin(bridgeOrigin, history.current().url);
    }

    void notify(const char* type, const P::String& value) {
        if (notices.size() < maxQueue)
            notices.push_back({type, value});
    }
    void fail(P::String reason) {
        error = std::move(reason);
        notify("error", error);
    }
    bool scriptsRunning() const { return document && document->scriptsRunning(); }
    bool queue(Command action, std::string_view value, P::String* submission = nullptr);
    void remember();
    void jump(std::string_view fragment);
    ResourceLoader::Result loadRemote(Page& entry, bool submitForm);
    bool load(Page& entry, Command action);
    void restoreFragment();
    void navigate();
    void createDocument(const Page& entry);
    void finishNavigation();
    void render(Page& entry);
    bool needsProcessing() const;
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

void reveal(lv_obj_t* page, lv_obj_t* target, int32_t margin = 0) {
    // The target usually sits in non-scrollable HTML wrappers. Walk
    // up to the view that actually owns the scroll range.
    if (!target)
        return;
    lv_obj_scroll_to_view_recursive(target, LV_ANIM_OFF);
    // Put the heading near the top so the lines that follow are readable.
    lv_area_t viewport, heading;
    lv_obj_get_coords(page, &viewport);
    lv_obj_get_coords(target, &heading);
    lv_obj_scroll_to_y(page, lv_obj_get_scroll_y(page) + heading.y1 - viewport.y1 - margin, LV_ANIM_OFF);
}

void anchor(lv_obj_t* page, std::string_view fragment) {
    reveal(page, Dom::objectOf(Dom::getElementById(fragment)));
}

P::String fold(const P::String& text) {
#ifndef LVGL_MOCK_ENABLED
    P::String out;
    uint32_t offset = 0;
    bool space = false;
    while (offset < text.size()) {
        const auto cp = lv_text_encoded_next(text.c_str(), &offset);
        if (cp <= 32 || cp == 0xa0 || cp == 0x202f) {
            space = !out.empty();
            continue;
        }
        if (space)
            out += ' ';
        space = false;
        StringUtils::appendUtf8(out, Font::caseGlyph(cp, TextCase::Lower));
    }
    return out;
#else
    return StringUtils::toLowerCopy(text);
#endif
}

// Re-scan on each step. A script may have changed the text or removed
// the previous match. Never retain a widget pointer across callbacks.
void textBlocks(lv_obj_t* obj, const P::String& needle, P::Array<lv_obj_t*>& found) {
    const bool field = lv_obj_check_type(obj, &lv_textarea_class) || lv_obj_check_type(obj, &lv_dropdown_class);
    if (field || lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN))
        return;
    bool block = lv_obj_check_type(obj, &lv_label_class);
#if LV_USE_SPAN
    block |= lv_obj_check_type(obj, &lv_spangroup_class);
#endif
    if (block) {
#ifndef LVGL_MOCK_ENABLED
        if (lv_obj_has_state(obj, LV_STATE_USER_4))
            lv_obj_remove_state(obj, LV_STATE_USER_4);
#endif
        const bool hit = !needle.empty() && fold(HtmlFlow::getText(obj)).find(needle) != P::String::npos;
        if (hit)
            found.push_back(obj);
        return;
    }
    const auto count = lv_obj_get_child_count(obj);
    for (decltype(lv_obj_get_child_count(obj)) i = 0; i < count; ++i)
        textBlocks(lv_obj_get_child(obj, i), needle, found);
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

bool View::queue(Command action, std::string_view value, P::String* submission) {
    if (value.find('\0') != value.npos)
        return false;
    switch (action) {
        case Command::Back:
        case Command::Forward:
        case Command::Reload:
            if (!history.destination(action))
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
            return document && canMessage() && document->enqueueMessage(value);
        case Command::Stop:
            break;
    }
    loader.reset();
    if (document)
        document->cancelImageTransfer(action == Command::Stop);
    next = {};
    postBody = {};
    if (action == Command::Html) {
        next = Page::fromHtml(value);
    } else if (action == Command::Load) {
        if (submission) {
            next = Page::fromPost(value);
            postBody = std::move(*submission);
        } else {
            next.url = P::String(value);
        }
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

TextMatch findText(std::string_view id, std::string_view text, int position) {
    auto* view = byId(id);
    if (!view || !view->page || text.size() > maxMessage)
        return {};
    Scope scope(view);
    P::Array<lv_obj_t*> blocks;
    textBlocks(view->page, fold(P::String(text)), blocks);
    if (blocks.empty())
        return {};
    const auto count = static_cast<int>(blocks.size());
    const int selected = position < 1 ? count : position > count ? 1 : position;
    auto* hit = blocks[selected - 1];
#ifndef LVGL_MOCK_ENABLED
    lv_obj_set_style_bg_color(hit, lv_color_hex(0xffc333), LV_STATE_USER_4);
    lv_obj_set_style_bg_opa(hit, LV_OPA_50, LV_STATE_USER_4);
    lv_obj_add_state(hit, LV_STATE_USER_4);
#endif
    reveal(view->page, hit, height() / 4);
    return {selected, count};
}

bool info(std::string_view id, Info& out) {
    auto* view = byId(id);
    if (!view)
        return false;
    out.url = view->history.empty() ? "" : view->history.current().url;
    out.title = view->document ? view->document->app.documentTitle : "";
    out.error = view->error;
    out.back = view->history.canGoBack();
    out.forward = view->history.canGoForward();
    out.loading = view->pending != Command::Stop;
    out.javascript = view->scriptsRunning();
    out.zoom = view->zoom.percent();
    return true;
}

bool setZoom(std::string_view id, int percent) {
    auto* view = byId(id);
    if (!view)
        return false;
    Scope scope(view);
    view->motion = view->direction = 0;
    return view->zoom.set(view->page, percent);
}

// Keep the line under the reader's finger fixed as the host moves its bars.
bool setViewport(std::string_view id, int top, int height) {
    auto* view = byId(id);
    if (!view || top < 0 || height < 1)
        return false;
    auto* frame = view->frame;
    auto* page = view->page;
    const int oldTop = lv_obj_get_y(frame);
    const int scroll = page ? lv_obj_get_scroll_y(page) : 0;
#ifndef LVGL_MOCK_ENABLED
    // Never hide controls if the expanded document cannot scroll back.
    if (page && height > lv_obj_get_height(frame)) {
        const int content = lv_obj_get_height(page) + scroll + lv_obj_get_scroll_bottom(page);
        if (content <= height + 12)
            return false;
    }
#endif
    lv_obj_set_y(frame, top);
    lv_obj_set_height(frame, height);
    lv_obj_update_layout(frame);
    if (page && scroll > 0) {
        const int target = std::max(1, scroll + top - oldTop);
        lv_obj_scroll_to_y(page, target, LV_ANIM_OFF);
    }
    view->motion = view->direction = 0;
    return true;
}

void View::scrolled(int before, int now) {
    const int delta = now - before;
    if (!delta || !scrollEvents)
        return;
    if ((motion < 0) != (delta < 0))
        motion = 0;
    motion += delta;
    if (std::abs(motion) >= 12 || now == 0) {
        direction = now == 0 || motion < 0 ? -1 : 1;
        motion = 0;
    }
}

#ifndef LVGL_MOCK_ENABLED
void View::onScroll(lv_event_t* event) {
    auto* view = static_cast<View*>(lv_event_get_user_data(event));
    auto* page = view->page;
    const int before = view->lastTop;
    view->lastTop = std::max(0, int(lv_obj_get_scroll_y(page)));
    auto* device = lv_indev_active();
    if (device && lv_indev_get_scroll_obj(device) == page)
        view->scrolled(before, view->lastTop);
}
#endif

void setListener(Listener callback) { listener = callback; }

bool localAllowed(std::string_view url) {
    auto* view = byFrame(g_core.app().viewport);
    if (!view || view->history.empty())
        return false;
    const auto& page = view->history.current();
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
    return view->history.current().url;
}

bool remote() {
    auto* view = byFrame(g_core.app().viewport);
    return view && !view->history.empty() && view->history.current().isRemote();
}

static Resource* findResource(std::string_view href, Kind kind) {
    auto* view = byFrame(g_core.app().viewport);
    if (!view || !view->document || view->history.empty())
        return nullptr;
    auto& resources = view->document->resources;
    if (resources.empty())
        return nullptr;
    const auto url = resourceUrl(view->history.current().url, href);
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

static void traceImage(const Resource& resource, const char* state) {
#ifdef TELAOS_SIM
    // Log the terminal path only, without credentials, query strings or fragments.
    const std::string_view url(resource.url);
    const auto path = url.substr(0, url.find_first_of("?#"));
    const auto name = path.substr(path.rfind('/') + 1, 96);
    LOG_I(Log::UI, "image[%.*s] %s", int(name.size()), name.data(), state);
#endif
}

#ifndef LVGL_MOCK_ENABLED
static lv_obj_t* decodeImage(Resource& item, lv_obj_t* parent, int32_t& w, int32_t& h, Svg::ImageStyle fit) {
    auto& data = item.bytes;
    lv_obj_t* img = nullptr;
    const char* reason = item.failure ? item.failure : "empty";
    if (item.png()) {
        item.image.header.magic = LV_IMAGE_HEADER_MAGIC;
        item.image.header.cf = LV_COLOR_FORMAT_RAW_ALPHA;
        item.image.data = reinterpret_cast<const uint8_t*>(data.data());
        item.image.data_size = data.size();
        img = lv_image_create(parent);
        lv_image_set_src(img, &item.image);
        reason = "png-decode";
    } else if (!data.empty() && !data.compare(0, 2, "\xff\xd8")) {
        img = Jpeg::create(parent, data, w, h);
        reason = "jpeg-decode";
    } else if (!data.empty() && data.find("<svg") != data.npos) {
        img = Svg::document(parent, data, w, h, fit);
        reason = data.size() > Svg::maxDocumentBytes ? "svg-size" : "svg-render";
    } else if (!data.empty()) {
        reason = data[0] == '\x89' ? "png-header" : "format";
    }
    const bool bitmap = img && lv_obj_check_type(img, &lv_image_class);
    if (bitmap && !prepareHtmlImage(img, w, h, fit.maxHeight)) {
        lv_obj_delete(img);
        img = nullptr;
    }
    traceImage(item, img ? "ready" : reason);
    return img;
}
#endif

lv_obj_t* webImage(lv_obj_t* parent, const P::String& src, const P::String& alt, int32_t& w, int32_t& h, Svg::ImageStyle fit) {
#ifndef LVGL_MOCK_ENABLED
    auto* item = findResource(src, Kind::Image);
    if (!item) {
#ifdef TELAOS_SIM
        LOG_I(Log::UI, "image[?] unavailable");
#endif
        return nullptr;
    }
    if (!item->deferred)
        return decodeImage(*item, parent, w, h, fit);
    auto& slots = byFrame(g_core.app().viewport)->document->slots;
    if (slots.size() >= maxReferences)
        return nullptr;
    auto slot = P::create<ImageSlot>();
    if (!slot)
        return nullptr;
    auto* box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(box, w > 0 ? w : 32, h > 0 ? h : 32);
    *slot = {item, box, w, h, alt, fit};
    lv_obj_add_event_cb(box, ImageSlot::removed, LV_EVENT_DELETE, slot.get());
    slots.push_back(std::move(slot));
    traceImage(*item, "deferred");
    return box;
#else
    return nullptr;
#endif
}

void Document::updateImages(const Page& page, const PageZoom& zoom) {
#ifndef LVGL_MOCK_ENABLED
    checked = lv_tick_get();
    if (transfer) {
        if (!transfer->poll())
            return;
        if (transfer->status == 200 && !transfer->body.empty()) {
            size_t total = transfer->body.size();
            for (const auto& item : resources) {
                if (item.deferred)
                    total += item.bytes.size();
            }
            if (total <= maxHtml)
                active->bytes = std::move(transfer->body);
            else
                active->failure = "byte-limit";
        } else
            active->failure = "http";
        transfer.reset();
        active = nullptr;
    }
    for (auto& item : resources)
        item.visible = false;
    for (auto& slot : slots) {
        if (!slot->box)
            continue;
        if (lv_obj_is_visible(slot->box)) {
            slot->resource->visible = true;
        } else if (slot->drawn) {
            lv_obj_clean(slot->box);
            slot->drawn = false;
        }
    }
    size_t retained = 0;
    for (auto& item : resources) {
        if (!item.deferred)
            continue;
        if (!item.visible && !item.bytes.empty()) {
            if (item.image.data)
                lv_image_cache_drop(&item.image);
            item.image = {};
            P::String{}.swap(item.bytes);
        }
        retained += item.bytes.size();
    }
    for (auto& slot : slots) {
        auto* box = slot->box;
        auto& item = *slot->resource;
        if (!box || slot->drawn || !lv_obj_is_visible(box))
            continue;
        if (!item.failure && item.bytes.empty()) {
            if (transfer || retained >= maxHtml)
                continue;
            transfer = P::create<Http::Request>();
            const bool allowed = transfer && transfer->fromDocument(page.url, item.url, page.local);
            const bool ok = allowed && transfer->start(item.url, "GET", nullptr, false, nullptr, {}, false);
            if (ok) {
                active = &item;
                continue;
            }
            item.failure = "blocked";
            transfer.reset();
        }
        int32_t w = slot->w, h = slot->h;
        auto* child = decodeImage(item, box, w, h, slot->fit);
        if (!child) {
            child = lv_label_create(box);
            lv_label_set_text(child, slot->alt.c_str());
        }
        lv_obj_remove_flag(child, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_update_layout(child);
        const bool natural = slot->w <= 0 || slot->h <= 0;
        if (natural)
            lv_obj_set_size(box, lv_obj_get_width(child), lv_obj_get_height(child));
        if (zoom.percent() != 100)
            zoom.apply(natural ? box : child);
        slot->drawn = true;
    }
#endif
}

void formError(const char* reason) {
    if (auto* view = byFrame(g_core.app().viewport))
        view->fail(reason);
}

void submit(P::String action, P::String data, bool post) {
    auto* view = byFrame(g_core.app().viewport);
    if (!view || view->history.empty())
        return;
    const auto& base = view->history.current().url;
    auto target = action.empty() ? base : Http::resolve(base, trimUrl(action));
    if (!post) {
        const auto hash = target.find('#');
        auto fragment = hash == target.npos ? P::String{} : target.substr(hash);
        target.resize(std::min(target.size(), target.find_first_of("?#")));
        target += "?";
        target += data;
        target += fragment;
    }
    if (target.size() > maxUrl) {
        view->fail("form-too-long");
        return;
    }
    const bool downgrade = base.compare(0, 6, "https:") == 0 && target.compare(0, 5, "http:") == 0;
    const bool blocked = !Http::valid(target) || downgrade || (post && !view->network);
    auto* submission = post ? &data : nullptr;
    const bool queued = !blocked && view->queue(Command::Load, target, submission);
    if (!queued) {
        view->fail("form-unsupported");
        return;
    }
    view->next.local = localAllowed(target);
}

bool follow(std::string_view href) {
    auto* view = byFrame(g_core.app().viewport);
    if (!view || href.empty() || href.size() > maxUrl)
        return false;
    if (href.front() == '#') {
        view->jump(href.substr(1));
        return true;
    }
    const bool remoteLink = Page::isRemoteUrl(href);
    if (remote() || (view->network && remoteLink)) {
        const auto address = Http::resolve(location(), href);
        const bool local = localAllowed(address);
        const bool ok = Http::valid(address) && view->queue(Command::Load, address);
        if (ok)
            view->next.local = local;
        return ok;
    }
    if (remoteLink) {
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

void View::remember() {
    if (!page || !document || history.empty())
        return;
    Scope scope(this);
    auto& entry = history.current();
    entry.remembered = true;
    entry.scroll = lv_obj_get_scroll_y(page);
    entry.form.capture();
}

void Document::configure(const P::String& root, const P::String& url, bool allowScripts) {
    app.resourceRoot = root;
    app.scriptsAllowed = allowScripts;
    auto directory = root;
    const auto file = std::string_view(url).substr(0, url.find_first_of("?#"));
    const auto slash = file.rfind('/');
    if (slash != file.npos) {
        directory += "/";
        directory.append(file.data(), slash);
    }
    app.setAppPath(directory);
}

void Document::build(const Page& entry, lv_obj_t* page, bool glyphFallback) {
    Dom::begin();
    const auto fragment = entry.fragment();
    if (!fragment.empty())
        Css::instance().fragment.assign(fragment.data(), fragment.size());
    HtmlFlow::renderDocument(entry.html().c_str(), page, glyphFallback);
    Dom::end();
    app.applyZIndex();
    if (!entry.form.empty()) {
        app.beginBinding();
        entry.form.restore();
        app.endBinding();
    }
}

bool Document::startScripts() {
#if TELA_SUPPORT_JS
    if (!app.documentHandlers && app.documentScripts.empty())
        return true;
    auto js = P::create<JsEngine>();
    if (!js || !js->init())
        return false;
    engine = std::move(js);
    app.documentScripts = {};
#endif
    return true;
}

bool Document::enqueueMessage(std::string_view message) {
#if TELA_SUPPORT_JS
    if (!engine || incoming.size() >= maxQueue)
        return false;
    if (message.size() > maxMessage)
        return false;
    incoming.emplace_back(message);
    return true;
#else
    return false;
#endif
}

bool Document::scriptsDue() const {
#if TELA_SUPPORT_JS
    return engine && (!incoming.empty() || engine->due());
#else
    return false;
#endif
}

void Document::processScripts() {
#if TELA_SUPPORT_JS
    if (engine->due())
        engine->tick();
    if (!incoming.empty()) {
        engine->post(incoming.front());
        incoming.erase(incoming.begin());
    }
#endif
}

void View::createDocument(const Page& entry) {
    // Delete objects before their strings, callbacks, CSS and VM.
    lv_obj_clean(frame);
    page = nullptr;
    document.reset();
    document = P::create<Document>(frame);
    if (!document || !document->app.documentTree) {
        document.reset();
        return;
    }
    Scope scope(this);
    const bool allowScripts = scripts && (!entry.isRemote() || remoteScripts);
    document->configure(root, entry.url, allowScripts);
    if (loader)
        document->resources = loader->takeResources();
    page = lv_obj_create(frame);
    if (!page) {
        document.reset();
        return;
    }
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, lv_pct(100), lv_pct(100));
    lastTop = motion = direction = 0;
#ifndef LVGL_MOCK_ENABLED
    if (scrollEvents)
        lv_obj_add_event_cb(page, onScroll, LV_EVENT_SCROLL, this);
#endif
    lv_obj_update_layout(frame);
}

void View::render(Page& entry) {
    createDocument(entry);
    if (!document) {
        entry.releaseTransientHtml();
        fail("out-of-memory");
        return;
    }

    Scope scope(this);
    document->build(entry, page, glyphFallback);
    entry.releaseTransientHtml();
    if (!document->startScripts()) {
        fail("javascript-init");
        return;
    }
    finishNavigation();
}

void View::finishNavigation() {
    // A startup script can jump to a fragment and reallocate the history.
    lv_obj_update_layout(page);
    if (zoom.percent() != 100) {
        zoom.apply(page);
        lv_obj_update_layout(page);
    }
    const auto& current = history.current();
    const auto fragment = current.fragment();
    if (current.remembered)
        lv_obj_scroll_to_y(page, current.scroll, LV_ANIM_OFF);
    else if (!fragment.empty())
        anchor(page, fragment);
    notify("load", current.url);
}

void View::jump(std::string_view fragment) {
    if (history.empty() || !page)
        return;
    const auto& current = history.current();
    auto url = current.url.substr(0, current.url.find('#')) + "#" + P::String(fragment);
    if (url.size() > maxUrl)
        return;
    if (url != current.url) {
        remember();
        history.pushFragment(std::move(url));
        notify("location", history.current().url);
    }
    Dom::targetFragment(fragment);
    if (fragment.empty())
        lv_obj_scroll_to_y(page, 0, LV_ANIM_OFF);
    else
        anchor(page, fragment);
}

void View::restoreFragment() {
    Scope scope(this);
    const auto& current = history.current();
    Dom::targetFragment(current.fragment());
    lv_obj_update_layout(page);
    lv_obj_scroll_to_y(page, current.scroll, LV_ANIM_OFF);
    notify("location", current.url);
}

ResourceLoader::Result View::loadRemote(Page& entry, bool submitForm) {
    using Result = ResourceLoader::Result;
    if (!loader) {
        loader = P::create<ResourceLoader>(remoteScripts, localNetwork, lang);
        const auto* submission = submitForm ? &postBody : nullptr;
        // The browser needs the attempted address even if the transport is offline.
        notify("loadstart", entry.url);
        const bool started = loader && loader->start(entry, submission);
        postBody = {};
        if (!started) {
            loader.reset();
            fail("network-unavailable");
            return Result::Failed;
        }
    }
    const auto result = loader->poll();
    if (result == Result::Ready)
        loader->finish(entry);
    if (result == Result::Failed) {
        fail(loader->error());
        loader.reset();
    }
    return result;
}

bool View::load(Page& entry, Command action) {
    if (entry.isInline())
        return true;
    if (!entry.isRemote()) {
        const auto* reason = ResourceLoader::readFile(root, entry);
        if (reason)
            fail(reason);
        return !reason;
    }
    if (!network) {
        notify("link", entry.url);
        return false;
    }

    const bool submitForm = action == Command::Load && entry.isPost();
    const auto result = loadRemote(entry, submitForm);
    if (result == ResourceLoader::Result::Pending)
        pending = action;
    return result == ResourceLoader::Result::Ready;
}

void View::navigate() {
    const auto action = pending;
    pending = Command::Stop;
    error.clear();
    if (page && history.withinDocument(action)) {
        remember();
        history.commit(action);
        restoreFragment();
        return;
    }

    const bool newPage = action == Command::Load || action == Command::Html;
    auto* target = newPage ? &next : history.destination(action);
    if (!target) {
        loader.reset();
        return;
    }
    if (!load(*target, action))
        return;

    remember();
    if (newPage)
        history.push(std::move(next));
    else
        history.commit(action);

    render(history.current());
    loader.reset();
}

bool View::needsProcessing() const {
    if (pending != Command::Stop || !notices.empty() || direction)
        return true;
    return document && (document->imagesDue() || document->scriptsDue());
}

void View::process() {
    if (pending != Command::Stop && notices.empty())
        navigate();
    if (scriptsRunning()) {
        Scope scope(this);
        document->processScripts();
    }
    const bool idle = pending == Command::Stop && document && !history.empty();
    if (idle && document->imagesDue())
        document->updateImages(history.current(), zoom);
    // A listener can issue another navigation. Process it on the next loop.
    if (!notices.empty()) {
        auto event = std::move(notices.front());
        notices.erase(notices.begin());
        if (listener)
            listener(id.c_str(), event.type, event.value);
    } else if (direction) {
        const bool down = direction > 0;
        direction = 0;
        if (listener && idle && !g_core.isKeyboardVisible())
            listener(id.c_str(), "scroll", down ? "down" : "up");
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
        if (view.needsProcessing()) {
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
    view->scrollEvents = attrs.get("scroll-events") == "true";
    view->glyphFallback = attrs.get("glyph-fallback") != "none";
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
        const auto html = StringUtils::decodeEntities(attrs.get("srcdoc"), StringUtils::EntityContext::Attribute);
        if (!view->queue(Command::Html, html))
            view->fail("too-large");
    } else if (attrs.has("src")) {
        if (!view->queue(Command::Load, attrs.get("src")))
            view->fail("invalid-path");
    }
    views->push_back(std::move(view));
}

#ifdef TELAOS_SIM
void wheelScrolled(lv_obj_t* object, int before) {
    auto* view = byFrame(lv_obj_get_parent(object));
    if (view && view->page == object)
        view->scrolled(before, lv_obj_get_scroll_y(object));
}

// Observe lazy loading without starting requests for offscreen slots. A
// completed fallback is a result too. Pixel checks decide if it is correct.
bool visibleImagesReady(lv_obj_t* frame) {
    auto* view = byFrame(frame);
    if (!view || !view->document || view->pending != Command::Stop)
        return false;
    lv_obj_update_layout(frame);
    for (const auto& slot : view->document->slots) {
        if (slot->box && !slot->drawn && lv_obj_is_visible(slot->box))
            return false;
    }
    return true;
}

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
            view->zoom = old->zoom;
            view->history = std::move(old->history);
            const bool sendingForm = old->pending == Command::Load && old->next.isPost();
            if (old->pending != Command::Stop && !sendingForm) {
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
