#include "utils/memory_manager.h"
#include "esp_heap_caps.h"
#include "hal/display_hal.h"
#include <Arduino.h>
#include <algorithm>

static size_t freeInternal() {
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

void* MemoryManager::alloc(size_t size) {
    if (size == 0) return nullptr;

    switch (m_mode) {
        case RAM: {
            void* p = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            if (p) return p;
            // DRAM exhausted → fallback to PSRAM
            return heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
        }

        case PSRAM:
            return heap_caps_malloc(size, MALLOC_CAP_SPIRAM);

        case Auto:
        default: {
            if (size <= DRAM_THRESHOLD && !m_dramLow) {
                void* p = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
                if (p) {
                    if (++m_allocCount >= PRESSURE_CHECK_INTERVAL) {
                        m_allocCount = 0;
                        m_dramLow = freeInternal() < DRAM_PRESSURE;
                    }
                    return p;
                }
                // DRAM alloc failed — switch to pressure mode
                m_dramLow = true;
            }
            return heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
        }
    }
}

void* MemoryManager::realloc(void* p, size_t new_size) {
    if (!p) return alloc(new_size);
    if (new_size == 0) { free(p); return nullptr; }

    // realloc in-place where possible (CAP_8BIT covers both DRAM and PSRAM)
    return heap_caps_realloc(p, new_size, MALLOC_CAP_8BIT);
}

void MemoryManager::free(void* p) {
    heap_caps_free(p);
}

void MemoryManager::makeRoom(size_t bytes) {
    const size_t free = freeInternal();
    const int lines = display_get_buffer_lines();
    const size_t stride = display_buffer_stride();
    if (free >= bytes || lines <= 1 || !stride)
        return;

    // Release just the missing whole rows. Stay usable even on very wide panels.
    const size_t missing = 1 + (bytes - free - 1) / stride;
    const int keep = missing >= size_t(lines) ? 1 : lines - static_cast<int>(missing);
    display_resize_buffer(keep);
    m_lastPressure = millis();
    m_growFailed = false;
}

void MemoryManager::balanceDisplay(bool appChanged) {
    constexpr uint32_t sampleMs = 100;
    constexpr uint32_t stableMs = 500;
    constexpr uint32_t retryMs = 5000;
    const uint32_t now = millis();
    if (!appChanged && now - m_lastCheck < sampleMs)
        return;
    m_lastCheck = now;

    const size_t free = freeInternal();
    if (free < BATCH) {
        makeRoom(BATCH + MARGIN);
        return;
    }

    // Wait for some headroom before growing. The first few rows released
    // under pressure must not be reclaimed on the very next sample.
    const int lines = display_get_buffer_lines();
    const int ceiling = display_get_boot_lines();
    const size_t stride = display_buffer_stride();
    const size_t growthLimit = BATCH + 2 * MARGIN;
    if (free < growthLimit + stride)
        m_lastPressure = now;
    const uint32_t delayMs = m_growFailed ? retryMs : stableMs;
    const bool stable = appChanged || now - m_lastPressure >= delayMs;
    const bool canGrow = stable && lines < ceiling && stride && free >= growthLimit + stride;
    if (canGrow) {
        const size_t room = (free - growthLimit) / stride;
        const size_t extra = std::min(room, size_t(ceiling - lines));
        m_growFailed = !display_resize_buffer(lines + static_cast<int>(extra));
        m_lastPressure = now;
    }

    // Small LVGL objects may use internal RAM again within the same app.
    if (m_dramLow && freeInternal() >= DRAM_PRESSURE + MARGIN)
        resetPressure();
}
