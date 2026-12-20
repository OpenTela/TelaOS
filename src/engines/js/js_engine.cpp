#ifdef TELA_HTML_JS
#include "engines/js/js_engine.h"
#include "core/core.h"
#include <lvgl.h>
#include <quickjs.h>
#include <chrono>
#include <cstdio>
#include <cstring>

namespace {
namespace Dom = UI::Dom;
using Clock = std::chrono::steady_clock;
JsEngine* active = nullptr;  // Dom dispatches events for one active tree.
Clock::time_point deadline;
constexpr auto kTimeSlice = std::chrono::milliseconds(200);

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
    const String first{ctx, JS_ToCString(ctx, argv[2])};
    const String second{ctx, JS_ToCString(ctx, argv[3])};
    if (!command.data || !first.data || !second.data)
        return JS_EXCEPTION;
    const std::string_view op(command.data), a(first.data), b(second.data);
    if (a.size() > 16384 || b.size() > 16384)
        return JS_ThrowRangeError(ctx, "DOM value too long");
    const auto text = [ctx](const P::String& s) { return JS_NewStringLen(ctx, s.data(), s.size()); };
    if (op == "log") {
        std::printf("[JS] %s\n", first.data);
        return JS_UNDEFINED;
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
    if (op == "setText")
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
    bool ready = false;
    runJsTask([&] {
        runtime_ = JS_NewRuntime();
        if (!runtime_)
            return;
        JS_SetMemoryLimit(runtime_, 8 * 1024 * 1024);
        JS_SetMaxStackSize(runtime_, 256 * 1024);
        context_ = JS_NewContext(runtime_);
        if (!context_)
            return;
        JS_SetInterruptHandler(runtime_, interrupt, nullptr);
        auto global = JS_GetGlobalObject(context_);
        JS_SetPropertyStr(context_, global, "__dom", JS_NewCFunction(context_, domCall, "__dom", 4));
        JS_FreeValue(context_, global);
        static constexpr char bindings[] =
#include "js_dom.inc"
        ;
        ready = evaluate(context_, bindings, "dom.js");
    });
    if (!ready)
        return false;
    active = this;
    Dom::setDispatch(dispatch);
    for (const auto& source : g_core.app().documentScripts)
        execute(source.c_str());
    call("__documentReady");
    return true;
}

bool JsEngine::execute(const char* source) {
    bool ok = false;
    runJsTask([&] { ok = evaluate(context_, source, "document.js"); });
    return ok;
}

bool JsEngine::call(const char* name) {
    int result = -1;
    runJsTask([&] { result = invoke(context_, name, 0, nullptr); });
    return result >= 0;
}

void JsEngine::dispatch(Dom::Event& e) {
    if (!active || executing)
        return;
    runJsTask([&] {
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
    });
}

void JsEngine::shutdown() {
    if (active == this) {
        Dom::setDispatch(nullptr);
        active = nullptr;
    }
    if (!runtime_)
        return;
    runJsTask([&] {
        if (context_)
            JS_FreeContext(context_);
        JS_FreeRuntime(runtime_);
    });
    context_ = nullptr;
    runtime_ = nullptr;
}
#endif
