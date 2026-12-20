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
    // Detached nodes are retained in the native tree until document teardown.
    bool reserveElement(unsigned count = 1) {
        if (count > 256 - created_)
            return false;
        created_ += count;
        return true;
    }
    bool due() const;
    void tick();
    void arm(uint32_t delay);
private:
    unsigned created_ = 0;
    uint32_t wake_ = 0;
    bool scheduled_ = false;
    DynamicApp* owner_ = nullptr;
    JSRuntime* runtime_ = nullptr;
    JSContext* context_ = nullptr;
    static void dispatch(UI::Dom::Event& event);
};
