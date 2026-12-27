#pragma once
/**
 * MemoryManager — Controls LVGL memory allocation strategy
 *
 * Modes:
 *   Auto  — small allocs → DRAM, large → PSRAM (default)
 *   RAM   — everything in DRAM (fast, limited)
 *   PSRAM — everything in PSRAM (saves DRAM for display buffer)
 *
 * Used by lv_custom_alloc.cpp for lv_malloc_core / lv_realloc_core.
 * Display buffer bypasses this entirely (uses heap_caps_malloc directly).
 *
 * Check display memory on the UI thread between refreshes. The allocator
 * never resizes the draw buffer while LVGL may still be using it.
 */

#include <cstddef>
#include <cstdint>

class MemoryManager {
public:
    enum Mode { Auto, RAM, PSRAM };

    static MemoryManager& instance() {
        static MemoryManager inst;
        return inst;
    }

    void setMode(Mode m) { m_mode = m; m_dramLow = false; m_allocCount = 0; }
    Mode mode() const { return m_mode; }
    
    void resetPressure() { m_dramLow = false; m_allocCount = 0; }

    /// While one lives, everything goes to PSRAM (what stays allocated for good: fonts loaded from
    /// files). The mode comes back after it, and what the manager knows of DRAM pressure stays.
    class InPsram {
    public:
        InPsram() : m_prev(instance().m_mode) { instance().m_mode = PSRAM; }
        ~InPsram() { instance().m_mode = m_prev; }
        InPsram(const InPsram&) = delete;
        InPsram& operator=(const InPsram&) = delete;
    private:
        Mode m_prev;
    };

    void* alloc(size_t size);
    void* realloc(void* p, size_t size);
    void  free(void* p);

    // A concrete request (e.g. BLE startup) can ask for space immediately.
    void makeRoom(size_t bytes);
    void balanceDisplay(bool appChanged = false);

private:
    MemoryManager() = default;
    Mode m_mode = Auto;
    bool m_dramLow = false;
    uint16_t m_allocCount = 0;

    uint32_t m_lastCheck = 0;
    uint32_t m_lastPressure = 0;
    bool m_growFailed = false;

    static constexpr size_t DRAM_THRESHOLD = 512;
    static constexpr uint16_t PRESSURE_CHECK_INTERVAL = 32;
    // At most this many bytes in small LVGL allocations between two samples.
    static constexpr size_t BATCH = DRAM_THRESHOLD * PRESSURE_CHECK_INTERVAL;
    static constexpr size_t MARGIN = BATCH / 4;
    // Allow one more batch to finish before the allocator checks pressure.
    static constexpr size_t DRAM_PRESSURE = 2 * BATCH + MARGIN;
};
