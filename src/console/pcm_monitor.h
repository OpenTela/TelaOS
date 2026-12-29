#pragma once

#include <cstddef>
#include <cstdint>

namespace PcmMonitor {
// Only the physical serial console can negotiate a stream, never BLE.
void configure();
bool consume(const char* line);
void poll();
void submit(const int16_t* samples, size_t count);
}
