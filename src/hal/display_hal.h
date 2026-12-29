#pragma once
/**
 * Display HAL — public API
 *
 * Board-independent display initialization and control.
 * Uses Device::inst() for hardware-specific operations.
 * Board builds use the panel dimensions supplied by the build.
 */

#include <lvgl.h>

#ifdef TELAOS_SIM
#define TELA_DISPLAY_CONFIGURE_RESOLUTION 1
bool display_configure_resolution(int32_t width, int32_t height);
#ifdef TELA_SUPPORT_32BPP
#define TELA_DISPLAY_CONFIGURE_COLOR 1
bool display_configure_mode(int32_t width, int32_t height, lv_color_format_t format);
#endif
int32_t display_get_width();
int32_t display_get_height();
#else
constexpr int32_t display_get_width() { return SCREEN_WIDTH; }
constexpr int32_t display_get_height() { return SCREEN_HEIGHT; }
#endif

// Divisors of three screen heights. On a 480-line panel LVGL draws
// 180, 90, 45 or 22 lines per pass (docs/ROADMAP.md, decision 28).
enum DisplayBuffer {
    BufferMicro   = 64,
    BufferSmall   = 32,
    BufferOptimal = 16,
    BufferMax     = 8
};

inline int display_buffer_lines(DisplayBuffer size) {
    const int lines = display_get_height() * 3 / static_cast<int>(size);
    return lines > 0 ? lines : 1;
}

// Initialize display hardware + LVGL (board-independent)
bool display_init();

// Dynamic buffer management
// Only resize between refreshes on the UI thread.
bool display_resize_buffer(int lines);
size_t display_buffer_stride();
int  display_get_buffer_lines();
int  display_get_boot_lines();    // max achieved at boot (fragmentation ceiling)

// LVGL thread safety
void display_lock();
void display_unlock();

// Framebuffer access (for screenshots; may return nullptr)
void* display_get_framebuffer();

// Brightness control (0=off, 255=max)
void display_set_brightness(uint8_t level);

// Sleep / Wake
// TODO: per-board implementation (light sleep + touch wakeup on ESP32, etc.)
void display_sleep();   // screen off, enter low-power mode: LVGL draws nothing until display_wake()
void display_wake(uint8_t level = 255);    // restore screen at this brightness: what changed meanwhile is drawn first
bool display_is_asleep();  // between display_sleep() and display_wake()
