#include "core/script_manager.h"
#include "core/state_store.h"
#include "core/core.h"
#include "utils/task_queue.h"
#include "core/call_queue.h"
#include "utils/log_config.h"
#include <Arduino.h>
#include <cstring>

static const char* TAG = "ScriptMgr";
static const char* VERSION = "1.7.0";

// How long a command to the timer service waits for room in its queue, and how many milliseconds
// the timer task gets to carry a stop out
static constexpr uint32_t kQueueWait = pdMS_TO_TICKS(20);
static constexpr int kStopWaits = 50;

IScriptEngine* ScriptManager::s_engine = nullptr;
uint32_t ScriptManager::s_timerSession = 0;
std::vector<ScriptManager::TimerContext*> ScriptManager::s_stranded;

void ScriptManager::timer_callback(TimerHandle_t xTimer) {
    // Runs in the FreeRTOS timer task, not in the loop. The context is only read: it lives until its
    // timer is surely stopped (shutdown)
    const TimerContext* ctx = static_cast<const TimerContext*>(pvTimerGetTimerID(xTimer));
    if (ctx && ctx->session == s_timerSession && ctx->callback[0]) {
        CallQueue::push(ctx->callback);
    }
}

bool ScriptManager::stopped(TimerHandle_t timer) {
    // Whether the timer task has carried the stop out. It runs the callbacks, one at a time: once the
    // timer is off its list, no callback is running and none is coming. Giving up means the task is
    // not getting round to it
    for (int waits = 0; xTimerIsTimerActive(timer); waits++) {
        if (waits == kStopWaits)
            return false;
        delay(1);
    }
    return true;
}

ScriptManager::~ScriptManager() {
    shutdown();
}

bool ScriptManager::init(IScriptEngine* engine) {
    if (!engine) {
        LOG_E(Log::LUA, "No engine provided");
        return false;
    }
    
    m_engine = engine;
    
    LOG_D(Log::LUA, "========================================");
    LOG_D(Log::LUA, "ScriptManager::init(%s) v%s", engine->name(), VERSION);
    LOG_D(Log::LUA, "========================================");
    
    // Init call queue and route calls to engine
    CallQueue::init();
    s_engine = engine;
    CallQueue::setHandler([](const P::String& funcName) {
        if (s_engine) {
            if (funcName.find('(') != P::String::npos) {
                s_engine->execute(funcName.c_str());
            } else {
                s_engine->call(funcName.c_str());
            }
        }
    });
    
    if (!m_engine->init()) {
        LOG_E(Log::LUA, "Engine init failed");
        return false;
    }
    
    loadState();
    g_core.syncWidgetValues();
    loadScript();
    setupTimers();
    setupOnclickHandler();
    setupOnTapHandler();
    setupOnHoldHandler();
    setupOnItemClickHandler();
    setupWidgetHandler();
    connectStateToUI();
    syncState();
    
    LOG_I(Log::LUA, "Init complete");
    return true;
}

void ScriptManager::shutdown() {
    if (!m_engine)
        return;  // never opened, or closed already
    
    // A callback that starts from now on belongs to the app that is closing: it finds another session
    // number and does nothing
    s_timerSession++;
    // The stops that failed at an earlier exit are tried again: the timer task may be getting round
    // to them by now
    m_timerContexts.insert(m_timerContexts.end(), s_stranded.begin(), s_stranded.end());
    s_stranded.clear();
    for (TimerContext* ctx : m_timerContexts) {
        // The callback runs in the timer task, with the priority of this loop: it may be in flight
        // right now. The context is freed once its timer is stopped and the timer task has carried the
        // stop out. The stop waits for room on the command queue: with no wait it fails when the queue
        // is full, and the timer outlives its app
        const bool timerOff = xTimerStop(ctx->timer, kQueueWait) == pdPASS && stopped(ctx->timer);
        if (timerOff) {
            xTimerDelete(ctx->timer, kQueueWait);
            delete ctx;
        } else {
            LOG_E(Log::LUA, "Timer of %s() is not stopped: kept until it is", ctx->callback);
            s_stranded.push_back(ctx);
        }
    }
    m_timerContexts.clear();
    
    CallQueue::shutdown();
    s_engine = nullptr;
    
    if (m_engine) {
        m_engine->shutdown();
        m_engine = nullptr;
    }
}

void ScriptManager::loadState() {
    auto& ui = g_core;
    int count = ui.stateCount();
    
    LOG_D(Log::LUA, "Loading state (%d vars):", count);
    
    for (int i = 0; i < count; i++) {
        const char* name = ui.stateVarName(i);
        const char* vtype = ui.stateVarType(i);
        const char* def = ui.stateVarDefault(i);
        
        LOG_V(Log::LUA, "  state.%s : %s = '%s'", name, vtype, def ? def : "");
        
        if (!name) continue;
        
        if (strcmp(vtype, "bool") == 0) {
            bool val = def && (strcmp(def, "true") == 0 || strcmp(def, "1") == 0);
            m_engine->setState(name, val);
        } else if (strcmp(vtype, "int") == 0) {
            int val = def ? atoi(def) : 0;
            m_engine->setState(name, val);
        } else {
            m_engine->setState(name, def ? def : "");
        }
    }
}

void ScriptManager::syncState() {
    auto& ui = g_core;
    int count = ui.stateCount();
    
    LOG_D(Log::LUA, "Syncing state (%d vars) through engine", count);
    
    for (int i = 0; i < count; i++) {
        const char* name = ui.stateVarName(i);
        if (!name) continue;
        
        P::String val = g_core.store().getAsString(name);
        m_engine->setState(name, val.c_str());
    }
}

void ScriptManager::loadScript() {
    auto& ui = g_core;
    const char* code = ui.scriptCode();
    const char* lang = ui.scriptLang();
    
    if (!code || !code[0]) {
        LOG_W(Log::LUA, "No script code");
        return;
    }
    
    LOG_D(Log::LUA, "Loading script (lang='%s', %d bytes)", lang, (int)strlen(code));
    m_engine->execute(code);
}

void ScriptManager::setupTimers() {
    auto& ui = g_core;
    int count = ui.timersCount();
    
    LOG_D(Log::LUA, "Setting up %d timers:", count);
    
    if (count == 0) {
        LOG_W(Log::LUA, "No timers found in HTML!");
        return;
    }
    
    for (int i = 0; i < count; i++) {
        int interval = ui.timerInterval(i);
        const char* callback = ui.timerCallback(i);
        
        LOG_D(Log::LUA, "  [%d] interval=%d callback=%s", i, interval, callback ? callback : "NULL");
        
        if (interval <= 0 || !callback) {
            LOG_W(Log::LUA, "  Skipping invalid timer");
            continue;
        }
        
        TimerContext* ctx = new TimerContext();
        strncpy(ctx->callback, callback, sizeof(ctx->callback) - 1);
        ctx->callback[sizeof(ctx->callback) - 1] = '\0';
        ctx->session = s_timerSession;
        // The service keeps the name as it is given: the context's copy lives as long as the timer may call
        ctx->timer = xTimerCreate(
            ctx->callback,
            pdMS_TO_TICKS(interval),
            pdTRUE,
            ctx,
            timer_callback
        );
        
        if (!ctx->timer) {
            LOG_E(Log::LUA, "Failed to create timer");
            delete ctx;
            continue;
        }
        
        LOG_D(Log::LUA, "  Timer created, starting...");
        
        m_timerContexts.push_back(ctx);
        
        if (xTimerStart(ctx->timer, kQueueWait) != pdPASS) {
            // Not started, so it never fires: deleted with the others at exit
            LOG_E(Log::LUA, "Failed to start timer");
            continue;
        }
        
        LOG_D(Log::LUA, "  Timer STARTED: %dms -> %s()", interval, callback);
    }
    
    LOG_D(Log::LUA, "Total timers running: %d", (int)m_timerContexts.size());
}

void ScriptManager::setupOnclickHandler() {
    LOG_D(Log::LUA, "Setting up onclick handler (via queue)");
    
    g_core.setOnClickHandler([](const char* func_name) {
        if (func_name && func_name[0]) {
            CallQueue::push(func_name);
        }
    });
}

void ScriptManager::setupOnTapHandler() {
    LOG_D(Log::LUA, "Setting up ontap handler (with x,y args)");
    
    s_engine = m_engine;
    
    g_core.setOnTapHandler([](const char* func_name, int x, int y) {
        if (s_engine && func_name && func_name[0]) {
            char call_str[128];
            snprintf(call_str, sizeof(call_str), "%s(%d, %d)", func_name, x, y);
            s_engine->execute(call_str);
        }
    });
}

void ScriptManager::setupOnItemClickHandler() {
    LOG_D(Log::LUA, "Setting up onitem handler (idx, value)");

    s_engine = m_engine;

    g_core.setOnItemClickHandler([](const char* func_name, int idx1, const char* value) {
        if (!s_engine || !func_name || !func_name[0]) return;
        // Lua-safe escape of `value` so the call string fn(1, "...") stays
        // valid whatever quotes/backslashes/newlines the array item contains.
        P::String esc;
        for (const char* p = value ? value : ""; *p; ++p) {
            switch (*p) {
                case '\\': esc += "\\\\"; break;
                case '"':  esc += "\\\""; break;
                case '\n': esc += "\\n";  break;
                case '\r': esc += "\\r";  break;
                case '\t': esc += "\\t";  break;
                default:   esc += *p;     break;
            }
        }
        char call_str[512];
        snprintf(call_str, sizeof(call_str), "%s(%d, \"%s\")",
                 func_name, idx1, esc.c_str());
        s_engine->execute(call_str);
    });
}

void ScriptManager::setupOnHoldHandler() {
    LOG_D(Log::LUA, "Setting up onhold handlers");
    
    s_engine = m_engine;
    
    g_core.setOnHoldHandler([](const char* func_name) {
        if (func_name && func_name[0]) {
            CallQueue::push(func_name);
        }
    });
    
    g_core.setOnHoldXYHandler([](const char* func_name, int x, int y) {
        if (s_engine && func_name && func_name[0]) {
            char call_str[128];
            snprintf(call_str, sizeof(call_str), "%s(%d, %d)", func_name, x, y);
            s_engine->execute(call_str);
        }
    });
}

void ScriptManager::setupWidgetHandler() {
    LOG_D(Log::LUA, "Setting up widget state change handler");
    
    s_engine = m_engine;
    
    g_core.setStateChangeHandler([](const char* var_name, const char* value) {
        if (s_engine && var_name) {
            s_engine->setStateSilent(var_name, value);
        }
    });
}

void ScriptManager::connectStateToUI() {
    LOG_D(Log::LUA, "Connecting state changes to UI via {bindings}");

    m_engine->onStateChange([](const char* key, const char* value) {
        UI::updateBinding(key, value);
    });

    // Retroactive flush: the script body runs before this callback is attached,
    // so any `state.foo = "..."` done at top-level wrote to the store but never
    // reached the UI. Push the current store values through the binding hook
    // now so those early writes overwrite the original <state> defaults that
    // were already rendered.
    auto& ui = g_core;
    int count = ui.stateCount();
    for (int i = 0; i < count; i++) {
        const char* name = ui.stateVarName(i);
        if (!name) continue;
        P::String val = g_core.store().getAsString(name);
        UI::updateBinding(name, val.c_str());
    }
}
