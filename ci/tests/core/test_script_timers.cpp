/**
 * Test: a timer of an app (<timer>) and the context its callback reads
 *
 * The callback runs in the FreeRTOS timer task, and the timer stops by a command that the task
 * carries out when it gets to it. The context has to outlive every callback: until the stop is
 * surely carried out, and for good when the task never gets to it. The timer service is scripted
 * here (ci/stubs/freertos/timers.h).
 */
#include <cstdio>
#include <string>
#include <vector>

#include "lvgl.h"
#include "lvgl_mock.h"
#include "freertos/timers.h"
#include "core/core.h"
#include "core/script_manager.h"
#include "core/call_queue.h"

static int g_passed = 0, g_total = 0;
#define TEST(name)     printf("  %-55s ", name); g_total++;
#define PASS()         do { printf("✓\n"); g_passed++; } while(0)
#define SECTION(name)  printf("\n%s:\n", name)

// What ScriptManager needs of an engine: the functions it is asked to call, by name
class Engine : public IScriptEngine {
public:
    std::vector<std::string> calls;

    bool init() override { return true; }
    bool execute(const char*) override { return true; }
    bool call(const char* func) override { calls.push_back(func); return true; }
    void setState(const char*, const char*) override {}
    void setState(const char*, int) override {}
    void setState(const char*, bool) override {}
    void setStateSilent(const char*, const char*) override {}
    const char* getStateString(const char*) override { return ""; }
    int getStateInt(const char*) override { return 0; }
    bool getStateBool(const char*) override { return false; }
    void setConfig(const char*, const char*) override {}
    void setConfig(const char*, int) override {}
    void setConfig(const char*, bool) override {}
    const char* getConfig(const char*) override { return ""; }
    void onStateChange(StateCallback) override {}
    const char* name() const override { return "Fake"; }
    void shutdown() override {}
};

// An app whose timers are the given tags
static std::string appWith(const std::string& timers) {
    return std::string(R"(
<app os="1.0">
  <ui default="/main">
    <page id="main" bgcolor="#000">
      <label align="center" y="10%">{status}</label>
    </page>
  </ui>
  <state>
    <string name="status" default="ready"/>
  </state>
)") + timers + R"(
  <script language="lua">
    function tick() end
  </script>
</app>
)";
}
static const std::string APP = appWith("  <timer interval=\"1000\" call=\"tick\"/>\n");

static ScriptManager* g_app = nullptr;
static Engine g_engine;

static void open(const char* html) {
    LvglMock::reset();
    lv_mock_clear_timers();
    LvglMock::create_screen(480, 480);
    g_core.store().clear();
    g_core.initDynamicApp(nullptr);
    g_core.render(html);
    g_app = new ScriptManager();
    const bool opened = g_app->init(&g_engine);
    if (!opened)
        printf("  ScriptManager::init failed\n");
}

static void close() {
    g_app->shutdown();
    delete g_app;
    g_app = nullptr;
}

// The timer task fires what is started; the loop task then runs what the callbacks queued
static void fire() {
    FakeTimers::fire();
    CallQueue::process();
}

// Nothing kept, no timer, no command waiting
static bool cleanSlate() {
    const bool noneKept = ScriptManager::strandedTimers() == 0;
    const bool noTimer = FakeTimers::count() == 0 && FakeTimers::pending() == 0;
    return noneKept && noTimer;
}

// What the test saw when a check failed
static void seen() {
    printf("✗ kept=%u timers=%u queued=%u calls=%u\n", (unsigned)ScriptManager::strandedTimers(),
           (unsigned)FakeTimers::count(), (unsigned)FakeTimers::pending(),
           (unsigned)g_engine.calls.size());
}

int main() {
    printf("=== Script Timers Tests ===\n");
    FakeTimers::reset();

    // ─── 1. The timer is started, and its callback reaches the engine from the loop task ───

    SECTION("1. A timer of the app: started by the timer task, fired by it");

    open(APP.c_str());

    TEST("made; its start waits for the timer task") {
        const bool ok = FakeTimers::count() == 1 && FakeTimers::pending() == 1;
        if (ok)
            PASS();
        else
            seen();
    }

    TEST("the task's turn, then its time comes twice: tick() is called twice") {
        FakeTimers::run();
        fire();
        fire();
        const std::vector<std::string> expected{"tick", "tick"};
        if (g_engine.calls == expected)
            PASS();
        else
            seen();
    }

    // ─── 2. A live service: the exit waits for the stop ───

    SECTION("2. The app closes while the timer task is busy for one turn");

    FakeTimers::stall(1);
    close();

    TEST("the stop is waited for, then the context is freed: nothing is kept") {
        if (ScriptManager::strandedTimers() == 0)
            PASS();
        else
            seen();
    }

    TEST("only the delete is left for the task; carried out, the timer is gone") {
        const bool oneQueued = FakeTimers::pending() == 1;
        FakeTimers::run();
        if (oneQueued && cleanSlate())
            PASS();
        else
            seen();
    }

    // ─── 3. A stalled service: the context is kept ───

    SECTION("3. The timer task stalls at the exit: the context is kept, its callback mute");

    FakeTimers::stall(0);
    open(APP.c_str());
    FakeTimers::run();      // the timer is started
    FakeTimers::stall(-1);  // and from now on the task carries nothing out
    close();

    TEST("the stop waits in the queue, and the context is kept") {
        const bool ok = ScriptManager::strandedTimers() == 1 && FakeTimers::pending() == 1;
        if (ok)
            PASS();
        else
            seen();
    }

    open(APP.c_str());  // the next app, while the task is still stalled
    g_engine.calls.clear();

    TEST("a late callback of the closed app does not reach the next app") {
        fire();  // the kept timer is still started: its callback runs
        if (g_engine.calls.empty())
            PASS();
        else
            printf("✗ %u calls, the first '%s'\n", (unsigned)g_engine.calls.size(),
                   g_engine.calls[0].c_str());
    }

    close();

    TEST("kept through the second exit as well") {
        if (ScriptManager::strandedTimers() == 1)
            PASS();
        else
            seen();
    }

    FakeTimers::stall(0);  // the task is free again
    open(APP.c_str());
    close();

    TEST("the next exit stops it: nothing is kept, no timer is left") {
        FakeTimers::run();
        if (cleanSlate())
            PASS();
        else
            seen();
    }

    // ─── 4. A full queue: no stop fits ───

    SECTION("4. The queue of the timer service is full at the exit: no stop fits");

    std::string tags;
    for (int i = 0; i < 10; i++)
        tags += "  <timer interval=\"1000\" call=\"many" + std::to_string(i) + "\"/>\n";
    const std::string MANY = appWith(tags);

    FakeTimers::stall(-1);
    open(MANY.c_str());

    TEST("ten starts wait in the queue: it is full") {
        const bool ok = FakeTimers::count() == 10 && FakeTimers::pending() == 10;
        if (ok)
            PASS();
        else
            seen();
    }

    close();

    TEST("no stop fits: ten contexts are kept") {
        const bool ok = ScriptManager::strandedTimers() == 10 && FakeTimers::pending() == 10;
        if (ok)
            PASS();
        else
            seen();
    }

    FakeTimers::stall(0);
    open(APP.c_str());
    g_engine.calls.clear();

    TEST("the starts are carried out late: ten callbacks fire, and only the new app's reaches it") {
        FakeTimers::run();
        fire();
        const std::vector<std::string> expected{"tick"};
        if (g_engine.calls == expected)
            PASS();
        else
            seen();
    }

    close();

    TEST("the next exit stops them all") {
        FakeTimers::run();
        if (cleanSlate())
            PASS();
        else
            seen();
    }

    // ─── 5. Closed before the timer task's first turn ───

    SECTION("5. The app closes before the timer task's first turn");

    FakeTimers::stall(-1);
    open(APP.c_str());
    close();

    TEST("nothing is kept: the stop and the delete queue up behind the start") {
        const bool ok = ScriptManager::strandedTimers() == 0 && FakeTimers::pending() == 3;
        if (ok)
            PASS();
        else
            seen();
    }

    FakeTimers::stall(0);
    g_engine.calls.clear();

    TEST("carried out in order — start, stop, delete — the timer never fires") {
        FakeTimers::run();
        fire();
        if (cleanSlate() && g_engine.calls.empty())
            PASS();
        else
            seen();
    }

    printf("\n");
    if (g_passed == g_total) {
        printf("✓ ALL %d SCRIPT TIMER TESTS PASSED\n", g_total);
    } else {
        printf("✗ %d/%d PASSED, %d FAILED\n", g_passed, g_total, g_total - g_passed);
    }
    return g_passed == g_total ? 0 : 1;
}
