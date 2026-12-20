#include "engines/js/js_engine.h"
#include "sim_heap.h"
#include "sim_stack.h"

void runJsTask(const std::function<void()>& task) {
    SimStack::onHost([&] {
        SimHeap::Host host;
        task();
    });
}
