#pragma once
// FreeRTOS software timers for the tests on stubs: a timer service the test scripts.
//
// On the watch a command to the service (start, stop, delete) waits in a queue of 10 until the
// timer task carries it out, and the task fires the started timers. Here the task gets its turn
// when the loop task blocks (delay(), Arduino.h) or the test says so; stalled (stall()), it carries
// nothing out for a while, as one busy with a long callback.
#include "FreeRTOS.h"

#include <cstddef>
#include <vector>

typedef void* TimerHandle_t;
typedef void (*TimerCallbackFunction_t)(TimerHandle_t);

#define pdMS_TO_TICKS(x) (x)
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define pdFAIL 0

namespace FakeTimers {

struct Timer {
    void* id;
    TimerCallbackFunction_t callback;
    bool active = false;   // started and not stopped: fires when its time comes
    bool deleted = false;  // delete carried out; forgotten at reset()
};

struct Command {
    enum Kind { Start, Stop, Delete } kind;
    Timer* timer;
};

struct Service {
    static constexpr size_t queueRoom = 10;  // as Arduino-ESP32 builds FreeRTOS
    std::vector<Timer*> timers;
    std::vector<Command> queue;
    int stalled = 0;  // turns the task is busy for; below zero, until stall(0)
};

inline Service& service() {
    static Service s;
    return s;
}

// The task carries the queued commands out, one at a time, in the order they came
inline void run() {
    std::vector<Command> queue;
    queue.swap(service().queue);
    for (const Command& cmd : queue) {
        cmd.timer->active = cmd.kind == Command::Start;
        cmd.timer->deleted = cmd.kind == Command::Delete;
    }
}

// The task is busy for `turns` of its: carries nothing out, and a blocked send has nothing to wait
// for. Below zero — until stall(0)
inline void stall(int turns) { service().stalled = turns; }

// A command goes into the queue. One with time to wait gets the task its turn first, as a blocked
// send does; a stalled task has none to give
inline bool send(Command cmd, uint32_t ticksToWait) {
    Service& s = service();
    if (s.queue.size() == Service::queueRoom) {
        const bool nothingToWaitFor = ticksToWait == 0 || s.stalled != 0;
        if (nothingToWaitFor)
            return false;
        run();
    }
    s.queue.push_back(cmd);
    return true;
}

// The loop task blocked: the task, of the same priority, gets its turn
inline void idle() {
    Service& s = service();
    if (s.stalled < 0)
        return;
    if (s.stalled > 0)
        s.stalled--;
    run();
}

// The time of every started timer has come: the task fires them. A callback may make timers, so
// they are taken by number, not by their place in the list
inline void fire() {
    const std::vector<Timer*>& timers = service().timers;
    for (size_t i = 0; i < timers.size(); i++) {
        Timer* t = timers[i];
        if (t->active && !t->deleted)
            t->callback(t);
    }
}

inline size_t count() {  // made and not deleted
    size_t n = 0;
    for (const Timer* t : service().timers) n += !t->deleted;
    return n;
}

inline size_t pending() { return service().queue.size(); }  // queued, not carried out

// Forgets every timer: before a test. A timer the firmware still holds would dangle
inline void reset() {
    for (Timer* t : service().timers) delete t;
    service() = Service();
}

}  // namespace FakeTimers

inline TimerHandle_t xTimerCreate(const char*, uint32_t period, int, void* id,
                                  TimerCallbackFunction_t callback) {
    if (period == 0 || !callback)
        return nullptr;  // FreeRTOS asserts the same
    FakeTimers::Timer* t = new FakeTimers::Timer{id, callback};
    FakeTimers::service().timers.push_back(t);
    return t;
}
inline int xTimerStart(TimerHandle_t t, uint32_t ticksToWait) {
    return FakeTimers::send({FakeTimers::Command::Start, static_cast<FakeTimers::Timer*>(t)}, ticksToWait)
               ? pdPASS
               : pdFAIL;
}
inline int xTimerStop(TimerHandle_t t, uint32_t ticksToWait) {
    return FakeTimers::send({FakeTimers::Command::Stop, static_cast<FakeTimers::Timer*>(t)}, ticksToWait)
               ? pdPASS
               : pdFAIL;
}
inline int xTimerDelete(TimerHandle_t t, uint32_t ticksToWait) {
    return FakeTimers::send({FakeTimers::Command::Delete, static_cast<FakeTimers::Timer*>(t)}, ticksToWait)
               ? pdPASS
               : pdFAIL;
}
inline int xTimerIsTimerActive(TimerHandle_t t) {
    return static_cast<FakeTimers::Timer*>(t)->active ? pdTRUE : pdFALSE;
}
inline void* pvTimerGetTimerID(TimerHandle_t t) { return static_cast<FakeTimers::Timer*>(t)->id; }
