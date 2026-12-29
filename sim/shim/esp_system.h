// esp_system.h for the simulator: ESP's memory figures come from the watch's heaps
// (sim_heap.cpp), as Arduino-ESP32 takes them from heap_caps. TelaCI keeps its own stub.
#pragma once

#include <cstdint>

#include "esp_heap_caps.h"

class EspClass {
public:
    uint32_t getFreeHeap() { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL); }
    uint32_t getMinFreeHeap() { return heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL); }
    uint32_t getHeapSize() { return heap_caps_get_total_size(MALLOC_CAP_INTERNAL); }
    uint32_t getMaxAllocHeap() { return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL); }
    uint32_t getPsramSize() { return heap_caps_get_total_size(MALLOC_CAP_SPIRAM); }
    uint32_t getFreePsram() { return heap_caps_get_free_size(MALLOC_CAP_SPIRAM); }
    uint32_t getMinFreePsram() { return heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM); }
    uint32_t getMaxAllocPsram() { return heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM); }
    const char* getChipModel() { return "ESP32-S3"; }
    uint32_t getCpuFreqMHz() { return 240; }
    void restart() {}
};
extern EspClass ESP;

// Free-function reboot used by OTA. Captured for host tests.
inline bool g_esp_restarted = false;
inline void esp_restart() { g_esp_restarted = true; }

#include <sys/time.h>

namespace SimTela {
time_t clockSource();
void setClockShift(int64_t seconds);
int64_t savedClockShift();
void restoreLocalZone();
}

#if !__has_include("core/system_clock.h")
// Older firmware calls settimeofday directly. Never pass it to the host.
inline int simSetTimeOfDay(const struct timeval* value, const void*) {
    SimTela::setClockShift(value->tv_sec - SimTela::clockSource());
    return 0;
}
#define settimeofday simSetTimeOfDay
#endif
