#include "core/script_features.h"
#if TELA_SUPPORT_JS
#include "engines/js/js_engine.h"
#include "core/core.h"
#include "ui/ui_webview.h"
#include <esp_heap_caps.h>
#include <lvgl.h>
#include <quickjs.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace {
namespace Dom = UI::Dom;
using Clock = std::chrono::steady_clock;
Clock::time_point deadline;
constexpr auto kTimeSlice = std::chrono::milliseconds(200);

// newlib does not supply malloc_usable_size to QuickJS. Keep the requested
// size with each allocation so the VM enforces its limit on every target.
struct alignas(std::max_align_t) Block {
    size_t size;
};

void release(void*, void* ptr) {
    if (ptr)
        heap_caps_free(static_cast<Block*>(ptr) - 1);
}

void* resize(void*, void* ptr, size_t size) {
    if (!size) {
        release(nullptr, ptr);
        return nullptr;
    }
    if (size > ScriptFeatures::jsHeap)
        return nullptr;
    auto* old = ptr ? static_cast<Block*>(ptr) - 1 : nullptr;
    auto* block = static_cast<Block*>(heap_caps_realloc(old, size + sizeof(Block), MALLOC_CAP_SPIRAM));
    if (!block)
        return nullptr;
    block->size = size;
    return block + 1;
}

void* allocate(void*, size_t size) {
    return resize(nullptr, nullptr, size);
}

void* zeroed(void*, size_t count, size_t size) {
    if (!size || count > ScriptFeatures::jsHeap / size)
        return nullptr;
    void* ptr = allocate(nullptr, count * size);
    if (ptr)
        std::memset(ptr, 0, count * size);
    return ptr;
}

size_t usable(const void* ptr) {
    return ptr ? (static_cast<const Block*>(ptr) - 1)->size : 0;
}

constexpr JSMallocFunctions memory{zeroed, allocate, release, resize, usable};

// A programmatic change (e.g. input.value) may synchronously trigger LVGL.
// It must not re-enter the VM or reset the current script's deadline.
bool executing = false;
struct Turn {
    explicit Turn(JSContext* ctx) {
        executing = true;
        deadline = Clock::now() + kTimeSlice;
        JS_UpdateStackTop(JS_GetRuntime(ctx));
    }
    ~Turn() { executing = false; }
};

int interrupt(JSContext*, void*) {
    return Clock::now() >= deadline;
}

bool check(JSContext* ctx, JSValue result) {
    if (!JS_IsException(result)) {
        JS_FreeValue(ctx, result);
        return true;
    }
    JSValue error = JS_GetException(ctx);
    const char* text = JS_ToCString(ctx, error);
    std::fprintf(stderr, "[JS] %.512s\n", text ? text : "exception");
    JS_FreeCString(ctx, text);
    JS_FreeValue(ctx, error);
    return false;
}

// Each script and event gets a single deadline, including its promise jobs.
void drain(JSContext* ctx) {
    auto* runtime = JS_GetRuntime(ctx);
    while (JS_IsJobPending(runtime) && Clock::now() < deadline) {
        JSContext* job = nullptr;
        const int status = JS_ExecutePendingJob(runtime, &job);
        if (status < 0 && job)
            check(job, JS_EXCEPTION);
        if (status <= 0)
            break;
    }
}

// The JS wrapper holds opaque DOM node numbers. No native pointers are exposed.
JSValue domCall(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (argc != 4 || !JS_IsNumber(argv[1]))
        return JS_ThrowTypeError(ctx, "Invalid DOM arguments");
    Dom::Node node = 0;
    if (JS_ToUint32(ctx, &node, argv[1]) < 0)
        return JS_EXCEPTION;
    struct String {
        JSContext* ctx;
        const char* data;
        ~String() { JS_FreeCString(ctx, data); }
    };
    const String command{ctx, JS_ToCString(ctx, argv[0])};
    size_t length = 0;
    const String first{ctx, JS_ToCStringLen(ctx, &length, argv[2])};
    const String second{ctx, JS_ToCString(ctx, argv[3])};
    if (!command.data || !first.data || !second.data)
        return JS_EXCEPTION;
    const std::string_view op(command.data), a(first.data, length), b(second.data);
    if (a.size() > 16384 || b.size() > 16384)
        return JS_ThrowRangeError(ctx, "DOM value too long");
    const auto text = [ctx](const P::String& s) { return JS_NewStringLen(ctx, s.data(), s.size()); };
    if (op == "fetch" || op == "response") {
        auto& slots = static_cast<JsEngine*>(JS_GetContextOpaque(ctx))->requests;
        if (op == "fetch") {
            for (unsigned i = 0; i < 4; ++i) {
                if (slots[i])
                    continue;
                auto request = P::create<Http::Request>();
                const char* method = node ? "POST" : "GET";
                const auto base = UI::WebView::location();
                const bool web = Http::valid(base);
                const auto url = web ? Http::resolve(base, a) : P::String(a);
                if (!request || !Http::valid(url))
                    break;
                const bool local = web && UI::WebView::localAllowed(url);
                if (web && !request->fromDocument(base, url, local))
                    break;
                const bool ok = request->start(url, method, second.data, false, nullptr, {}, !web);
                if (!ok)
                    break;
                slots[i] = std::move(request);
                return JS_NewUint32(ctx, i);
            }
            return JS_ThrowTypeError(ctx, "Cannot start request");
        }
        if (node >= 4 || !slots[node])
            return JS_ThrowTypeError(ctx, "Missing request");
        if (!slots[node]->poll())
            return JS_NULL;
        auto request = std::move(slots[node]);
        const bool redirect = request->status >= 300 && request->status < 400;
        if (!request->status || redirect)
            return JS_ThrowTypeError(ctx, "Network error");
        auto result = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, result, "status", JS_NewInt32(ctx, request->status));
        JS_SetPropertyStr(ctx, result, "url", text(request->url));
        JS_SetPropertyStr(ctx, result, "body", text(request->body));
        return result;
    }
    if (op == "clock")
        return JS_NewUint32(ctx, lv_tick_get());
    if (op == "arm") {
        static_cast<JsEngine*>(JS_GetContextOpaque(ctx))->arm(node);
        return JS_UNDEFINED;
    }
    if (op == "bridge")
        return JS_NewBool(ctx, UI::WebView::bridgeAllowed());
    if (op == "embedded")
        return JS_NewBool(ctx, g_core.app().viewport != nullptr);
    if (op == "title")
        return text(g_core.app().documentTitle);
    using UI::WebView::Command;
    if (op == "origin")
        return text(P::String(Http::origin(UI::WebView::location())));
    if (op == "location")
        return text(UI::WebView::location());
    if (op == "assign")
        return JS_NewBool(ctx, UI::WebView::follow(a));
    if (op == "back")
        return JS_NewBool(ctx, UI::WebView::navigate(Command::Back));
    if (op == "forward")
        return JS_NewBool(ctx, UI::WebView::navigate(Command::Forward));
    if (op == "reload")
        return JS_NewBool(ctx, UI::WebView::navigate(Command::Reload));
    if (op == "post")
        return JS_NewBool(ctx, UI::WebView::message(a));
    if (op == "log") {
        std::printf("[JS] %s\n", first.data);
        return JS_UNDEFINED;
    }
    if (op == "language")
        return text(UI::WebView::language());
    if (op == "fragment") {
        Dom::Node ref = 0;
        if (JS_ToUint32(ctx, &ref, argv[2]) < 0)
            return JS_EXCEPTION;
        auto* engine = static_cast<JsEngine*>(JS_GetContextOpaque(ctx));
        const auto count = 1 + std::count(b.begin(), b.end(), '<');
        const bool full = UI::WebView::remote() && !engine->reserveElement(count);
        if (full)
            return JS_ThrowRangeError(ctx, "Page element limit");
        if (!Dom::insertHtml(node, ref, b))
            return JS_ThrowTypeError(ctx, "Invalid HTML insertion point");
        return JS_UNDEFINED;
    }
    if (op == "create") {
        auto* engine = static_cast<JsEngine*>(JS_GetContextOpaque(ctx));
        if (UI::WebView::remote() && !engine->reserveElement())
            return JS_ThrowRangeError(ctx, "Page element limit");
        const auto created = Dom::createElement(a);
        if (!created)
            return JS_ThrowRangeError(ctx, "Invalid tag or document too large");
        return JS_NewUint32(ctx, created);
    }
    if (op == "parent")
        return JS_NewUint32(ctx, Dom::parentOf(node));
    if (op == "first")
        return JS_NewUint32(ctx, Dom::firstChild(node));
    if (op == "next")
        return JS_NewUint32(ctx, Dom::nextSibling(node));
    if (op == "insert" || op == "detach") {
        Dom::Node child = 0, ref = 0;
        if (JS_ToUint32(ctx, &child, argv[2]) < 0)
            return JS_EXCEPTION;
        if (JS_ToUint32(ctx, &ref, argv[3]) < 0)
            return JS_EXCEPTION;
        auto result = op == "insert" ? Dom::insertBefore(node, child, ref) : Dom::removeChild(node, child);
        if (result != Dom::TreeChange::Done)
            return JS_ThrowTypeError(ctx, "Invalid tree change");
        return JS_UNDEFINED;
    }
    if (op == "css")
        return text(Dom::cssText(node));
    if (op == "checked") {
        auto* obj = Dom::objectOf(node);
        if (obj)
            return JS_NewBool(ctx, lv_obj_has_state(obj, LV_STATE_CHECKED));
        P::String value;
        return JS_NewBool(ctx, Dom::getAttribute(node, "checked", value));
    }
    if (op == "id")
        return JS_NewUint32(ctx, Dom::getElementById(a));
    if (op == "query") {
        Dom::Node found = 0;
        if (!Dom::querySelector(node, a, found))
            return JS_ThrowSyntaxError(ctx, "Invalid selector");
        return JS_NewUint32(ctx, found);
    }
    if (op == "all") {
        P::Array<Dom::Node> found;
        if (!Dom::querySelectorAll(node, a, found))
            return JS_ThrowSyntaxError(ctx, "Invalid selector");
        JSValue list = JS_NewArray(ctx);
        if (JS_IsException(list))
            return list;
        uint32_t i = 0;
        for (auto item : found) {
            const int rc = JS_SetPropertyUint32(ctx, list, i++, JS_NewUint32(ctx, item));
            if (rc < 0) {
                JS_FreeValue(ctx, list);
                return JS_EXCEPTION;
            }
        }
        return list;
    }
    if (op == "text")
        return text(Dom::textContent(node));
    if (op == "tag")
        return text(Dom::tagName(node));
    if (op == "value") {
        auto* obj = Dom::objectOf(node);
        if (obj && lv_obj_check_type(obj, &lv_textarea_class))
            return JS_NewString(ctx, lv_textarea_get_text(obj));
        P::String value;
        Dom::getAttribute(node, "value", value);
        return text(value);
    }
    if (op == "get") {
        P::String value;
        return Dom::getAttribute(node, a, value) ? text(value) : JS_NULL;
    }
    if (op == "style") {
        P::String value;
        bool important = false;
        Dom::styleProperty(node, a, value, important);
        return text(value);
    }
    if (op == "listen")
        return JS_NewBool(ctx, Dom::listen(node, a));
    if (op == "cssText")
        Dom::setCssText(node, a);
    else if (op == "setText")
        Dom::setTextContent(node, a);
    else if (op == "set")
        Dom::setAttribute(node, a, b);
    else if (op == "remove")
        Dom::removeAttribute(node, a);
    else if (op == "setStyle")
        Dom::setStyleProperty(node, a, b);
    return JS_UNDEFINED;
}

bool evaluate(JSContext* ctx, const char* source, const char* file) {
    Turn turn(ctx);
    const bool ok = check(ctx, JS_Eval(ctx, source, std::strlen(source), file, JS_EVAL_TYPE_GLOBAL));
    drain(ctx);
    return ok;
}

int invoke(JSContext* ctx, const char* name, int count, JSValue* args) {
    Turn turn(ctx);
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue fn = JS_GetPropertyStr(ctx, global, name);
    int32_t flags = 0;
    if (JS_IsFunction(ctx, fn)) {
        JSValue result = JS_Call(ctx, fn, global, count, args);
        if (JS_IsNumber(result))
            JS_ToInt32(ctx, &flags, result);
        if (!check(ctx, result))
            flags = -1;
    } else {
        flags = -1;
    }
    check(ctx, fn);
    JS_FreeValue(ctx, global);
    drain(ctx);
    return flags;
}

}  // namespace

bool JsEngine::init() {
    runtime_ = JS_NewRuntime2(&memory, nullptr);
    if (!runtime_)
        return false;
    JS_SetMemoryLimit(runtime_, ScriptFeatures::jsHeap);
    JS_SetMaxStackSize(runtime_, ScriptFeatures::jsStack);
    context_ = JS_NewContext(runtime_);
    if (!context_)
        return false;
    JS_SetContextOpaque(context_, this);
    JS_SetInterruptHandler(runtime_, interrupt, nullptr);
    auto global = JS_GetGlobalObject(context_);
    JS_SetPropertyStr(context_, global, "__dom", JS_NewCFunction(context_, domCall, "__dom", 4));
    JS_FreeValue(context_, global);
    static constexpr char bindings[] =
#include "js_dom.inc"
    ;
    if (!evaluate(context_, bindings, "dom.js"))
        return false;
    owner_ = &g_core.app();
    owner_->jsEngine = this;
    Dom::setDispatch(dispatch);
    for (const auto& source : g_core.app().documentScripts)
        execute(source.c_str());
    call("__documentReady");
    return true;
}

bool JsEngine::execute(const char* source) {
    return evaluate(context_, source, "document.js");
}

bool JsEngine::call(const char* name) {
    return invoke(context_, name, 0, nullptr) >= 0;
}

void JsEngine::dispatch(Dom::Event& e) {
    auto* active = g_core.app().jsEngine;
    if (!active || executing)
        return;
    auto* ctx = active->context_;
    JSValue args[] = {JS_NewStringLen(ctx, e.type.data(), e.type.size()), JS_NewUint32(ctx, e.target),
                      JS_NewUint32(ctx, e.currentTarget), JS_NewBool(ctx, e.defaultPrevented)};
    const int flags = invoke(ctx, "__dispatch", 4, args);
    for (auto value : args)
        JS_FreeValue(ctx, value);
    if (flags >= 0) {
        e.defaultPrevented |= (flags & 1) != 0;
        e.stopped |= (flags & 2) != 0;
    }
}

bool JsEngine::post(const P::String& data) {
    auto value = JS_NewStringLen(context_, data.data(), data.size());
    const auto flags = invoke(context_, "__message", 1, &value);
    JS_FreeValue(context_, value);
    return flags >= 0;
}

void JsEngine::arm(uint32_t delay) {
    wake_ = lv_tick_get() + delay;
    scheduled_ = delay != UINT32_MAX;
}

bool JsEngine::due() const {
    return scheduled_ && int32_t(lv_tick_get() - wake_) >= 0;
}

void JsEngine::tick() {
    scheduled_ = false;
    if (!call("__timers"))
        scheduled_ = false;
}

void JsEngine::shutdown() {
    scheduled_ = false;
    if (owner_ && owner_->jsEngine == this) {
        if (owner_ == &g_core.app())
            Dom::setDispatch(nullptr);
        owner_->jsEngine = nullptr;
    }
    for (auto& request : requests)
        request.reset();
    owner_ = nullptr;
    if (context_)
        JS_FreeContext(context_);
    if (runtime_)
        JS_FreeRuntime(runtime_);
    context_ = nullptr;
    runtime_ = nullptr;
}
#endif
