#pragma once

#include "core/script_engine.h"
#include "core/call_queue.h"
#include <freertos/FreeRTOS.h>
#include <freertos/timers.h>
#include <vector>
#include <string>

/**
 * ScriptManager - Bridge between HTML parser and ScriptEngine
 */
class ScriptManager {
private:
    IScriptEngine* m_engine = nullptr;
    
    // What the callback of a timer reads. It lives until the timer is surely stopped (shutdown)
    struct TimerContext {
        char callback[32];
        uint32_t session;      // the app it was made for (s_timerSession): of an earlier one, mute
        TimerHandle_t timer;
    };
    std::vector<TimerContext*> m_timerContexts;
    
    static IScriptEngine* s_engine;
    // +1 when an app closes: a callback that starts after that finds another number and does nothing
    static uint32_t s_timerSession;
    // The contexts of timers the timer task has not stopped yet. Nothing frees them until it does:
    // should a callback still come, it reads memory that is its own
    static std::vector<TimerContext*> s_stranded;
    static void timer_callback(TimerHandle_t xTimer);
    static bool stopped(TimerHandle_t timer);
    
public:
    ~ScriptManager();
    
    bool init(IScriptEngine* engine);
    void shutdown();
    IScriptEngine* engine() { return m_engine; }
    /// Contexts of timers that could not be stopped at an app's exit (the log names the timers)
    static size_t strandedTimers() { return s_stranded.size(); }
    
private:
    void loadState();
    void syncState();
    void loadScript();
    void setupTimers();
    void setupOnclickHandler();
    void setupOnTapHandler();
    void setupOnHoldHandler();
    void setupOnItemClickHandler();
    void setupWidgetHandler();
    void connectStateToUI();
};
