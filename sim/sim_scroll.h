#pragma once

#include <cstdint>

namespace Sim {

struct ScrollInput {
    int x = 0, y = 0;            // panel coordinates
    float right = 0, down = 0;   // wheel steps, including fractional trackpad motion
    uint32_t timestamp = 0;
    bool shortcut = false;
};

class ScrollController {
public:
    void apply(const ScrollInput& input);

private:
    int step(const ScrollInput& input, float amount, const void* target, bool horizontal);
    const void* target_ = nullptr;  // identity only, never dereferenced
    uint32_t last_ = 0;
    float fraction_ = 0;
    bool horizontal_ = false;
    bool stepped_ = false;
};

} // namespace Sim
