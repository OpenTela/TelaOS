#include "sim_stack.h"
#include "sim_stack_report.h"

#include <cstdio>
#include <cstdlib>

namespace {

__attribute__((noinline)) void descend(unsigned depth) {
    volatile unsigned char frame[512];
    frame[0] = 0;
    frame[sizeof frame - 1] = static_cast<unsigned char>(depth);
    if (depth)
        descend(depth - 1);
    else {
        std::puts("firmware continued");
        std::fflush(stdout);
    }
    if (frame[sizeof frame - 1] != depth)
        std::puts("frame changed");
}

}  // namespace

int main() {
#ifdef _WIN32
    if (const auto monitored = SimStack::monitor())
        std::_Exit(*monitored);
#endif
    SimStack::init(8192, 8192);
    SimStack::setScenario("stack_probe:1", "descend");
    SimStack::run([] { descend(32); });
    return 0;
}
