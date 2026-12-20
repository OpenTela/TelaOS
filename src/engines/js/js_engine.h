#pragma once
#include "core/base_script_engine.h"
#include "ui/dom.h"
#include "core/http.h"

class DynamicApp;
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
    bool post(const P::String& data);

    P::Ptr<Http::Request> requests[4];
    bool due() const;
    void tick();
    void arm(uint32_t delay);
private:
    uint32_t wake_ = 0;
    bool scheduled_ = false;
    DynamicApp* owner_ = nullptr;
    JSRuntime* runtime_ = nullptr;
    JSContext* context_ = nullptr;
    static void dispatch(UI::Dom::Event& event);
};
