#pragma once
#include "core/base_script_engine.h"
#include "ui/dom.h"

struct JSContext;
struct JSRuntime;

// Each standalone document owns one realm. No JS state is shared with BAX.
class JsEngine final : public BaseScriptEngine {
public:
    ~JsEngine() override { shutdown(); }
    bool init() override;
    bool execute(const char* source) override;
    bool call(const char* name) override;
    const char* name() const override { return "JavaScript"; }
    void shutdown() override;

private:
    JSRuntime* runtime_ = nullptr;
    JSContext* context_ = nullptr;
    static void dispatch(UI::Dom::Event& event);
};

// A target provides the stack and allocator for its JS runtime.
void runJsTask(const std::function<void()>& task);
