/**
 * Display HAL — board-independent LVGL initialization.
 *
 * All hardware-specific work is delegated to Device::inst().
 * This file only knows about LVGL, buffers, and mutexes.
 */

#include "display_hal.h"
#include "hal/lv_fs_sd.h"
#include "device.h"
#include "ui/ui_touch.h"
#include <Arduino.h>
#include "esp_heap_caps.h"

// ============================================
// State
// ============================================
static lv_color_t*      s_buf       = nullptr;
static size_t            s_bufSize   = 0;
static int               s_bufLines  = 0;
static int               s_bootLines = 0;      // max achieved at boot (fragmentation ceiling)
static lv_display_t*     s_display   = nullptr;
static SemaphoreHandle_t s_mutex     = nullptr;
#ifdef TELA_DISPLAY_CONFIGURE_COLOR
static lv_color_format_t s_format = LV_COLOR_FORMAT_RGB565;
#else
static constexpr lv_color_format_t s_format = LV_COLOR_FORMAT_RGB565;
#endif

static size_t bufferRowBytes(int32_t width, lv_color_format_t format) {
#ifdef TELA_DISPLAY_CONFIGURE_COLOR
    if (format == LV_COLOR_FORMAT_XRGB8888)
        return lv_draw_buf_width_to_stride(width, format);
#else
    (void)format;
#endif
    // Keep the existing RGB565 allocation budget for board profiles.
    return static_cast<size_t>(width) * sizeof(lv_color_t);
}

#ifdef TELA_DISPLAY_CONFIGURE_RESOLUTION
static int32_t s_width = SCREEN_WIDTH;
static int32_t s_height = SCREEN_HEIGHT;

static bool configureResolution(int32_t width, int32_t height, lv_color_format_t format) {
    if (width <= 0 || height <= 0)
        return false;
    if (s_display) {
        const auto stride = lv_draw_buf_width_to_stride(width, format);
        if (!s_buf || stride > s_bufSize)
            return false;
        s_width = width;
        s_height = height;
        s_bufLines = static_cast<int>(s_bufSize / bufferRowBytes(width, format));
        if (!s_bufLines)
            s_bufLines = 1;
        s_bootLines = s_bufLines;
#ifdef TELA_DISPLAY_CONFIGURE_COLOR
        if (s_format != format)
            lv_display_set_color_format(s_display, format);
#endif
        lv_display_set_resolution(s_display, width, height);
        lv_display_set_buffers(s_display, s_buf, nullptr, s_bufSize, LV_DISPLAY_RENDER_MODE_PARTIAL);
        return true;
    }
    s_width = width;
    s_height = height;
    return true;
}

bool display_configure_resolution(int32_t width, int32_t height) {
    return configureResolution(width, height, s_format);
}

#ifdef TELA_DISPLAY_CONFIGURE_COLOR
bool display_configure_mode(int32_t width, int32_t height, lv_color_format_t format) {
    const bool unsupportedFormat = format != LV_COLOR_FORMAT_RGB565 && format != LV_COLOR_FORMAT_XRGB8888;
    if (unsupportedFormat)
        return false;
    if (!configureResolution(width, height, format))
        return false;
    s_format = format;
    return true;
}
#endif

int32_t display_get_width() { return s_width; }
int32_t display_get_height() { return s_height; }
#endif

// ============================================
// display_init
// ============================================
bool display_init() {
    Serial.println("\n[Display] Initializing...");

    auto& dev = Device::inst();

    // 1. Backlight off during init
    dev.setBrightness(0);

    // 2. Panel controller init (ST7701 / ILI9341 / etc.)
    if (!dev.initPanel()) {
        Serial.println("[Display] ERROR: initPanel() failed!");
        return false;
    }

    // 3. Touch controller init
    if (!dev.initTouch()) {
        Serial.println("[Display] WARNING: initTouch() failed");
        // Non-fatal: display works without touch
    }

    // 4. Backlight on
    dev.setBrightness(255);
    Serial.println("[Backlight] ON (100%)");

    // 5. LVGL core init
    Serial.println("[LVGL] Init...");
    lv_init();
    lv_tick_set_cb([]() -> uint32_t { return millis(); });

    // PNG decoder status
    #if LV_USE_LODEPNG
    Serial.println("[LVGL] lodepng decoder ready");
    #elif LV_USE_PNG
    Serial.println("[LVGL] PNG decoder ready");
    #else
    Serial.println("[LVGL] WARNING: No PNG decoder!");
    #endif

    // Filesystem
    #if LV_USE_FS_STDIO
    Serial.println("[LVGL] FS STDIO ready (C: -> /littlefs)");
    #endif
    LvFsSd::registerDrive();   // A: -> /sd (SD card)

    // 6. Allocate LVGL draw buffer (DRAM, fallback chain)
    const DisplayBuffer fallback[] = { BufferMax, BufferOptimal, BufferSmall, BufferMicro };
    s_buf = nullptr;

    for (int i = 0; i < 4 && !s_buf; i++) {
        s_bufLines = display_buffer_lines(fallback[i]);
        s_bufSize  = bufferRowBytes(display_get_width(), s_format) * s_bufLines;
        s_buf = (lv_color_t*)heap_caps_malloc(s_bufSize, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (!s_buf) {
            Serial.printf("[LVGL] Buffer %d lines (%u bytes) — not enough DRAM\n",
                          s_bufLines, (unsigned)s_bufSize);
        }
    }

    if (!s_buf) {
        Serial.println("[LVGL] FATAL: Cannot allocate ANY buffer!");
        return false;
    }

    Serial.printf("[LVGL] Buffer: %d lines x 1 (%u bytes)\n", s_bufLines, (unsigned)s_bufSize);
    s_bootLines = s_bufLines;  // remember ceiling for later resize

    // 7. Create LVGL display — flush callback from Device (raw function pointer)
    s_display = lv_display_create(display_get_width(), display_get_height());
    lv_display_set_color_format(s_display, s_format);
    lv_display_set_flush_cb(s_display, dev.getFlushCallback());
    lv_display_set_buffers(s_display, s_buf, nullptr, s_bufSize, LV_DISPLAY_RENDER_MODE_PARTIAL);

    // 8. Create LVGL input device — touch callback from Device (raw function pointer)
    lv_indev_t* indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, dev.getTouchCallback());

    // 9. Virtual touch device for remote control (tap/swipe simulation)
    TouchSim::init();

    // 10. Mutex
    s_mutex = xSemaphoreCreateMutex();

    Serial.println("[LVGL] OK");
    Serial.println("[Display] Ready!");
    return true;
}

// ============================================
// Thread safety
// ============================================
void display_lock() {
    if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY);
}

void display_unlock() {
    if (s_mutex) xSemaphoreGive(s_mutex);
}

// ============================================
// Framebuffer (for screenshots)
// ============================================
void* display_get_framebuffer() {
    return nullptr;
}

void display_set_brightness(uint8_t level) {
    Device::inst().setBrightness(level);
}

static bool s_asleep = false;

void display_sleep() {
    // TODO: per-board light sleep with touch wakeup
    //   ESP4848:   esp_light_sleep_start() + GPIO wakeup on touch INT
    //   TWatch:    AXP power off display + ext0 wakeup
    //   ESP8048:   TBD
    Device::inst().setBrightness(0);
    // Nobody sees the screen: LVGL draws nothing. Invalidation off, or the first change would
    // wake the refresh timer again (LV_EVENT_REFR_REQUEST); the app runs on, the touch is read
    if (s_display && !s_asleep) {
        lv_display_enable_invalidation(s_display, false);
        if (lv_timer_t* refr = lv_display_get_refr_timer(s_display))
            lv_timer_pause(refr);
    }
    s_asleep = true;
}

void display_wake() {
    // TODO: per-board wake sequence (re-init panel if needed)
    if (s_display && s_asleep) {
        lv_display_enable_invalidation(s_display, true);
        if (lv_timer_t* refr = lv_display_get_refr_timer(s_display))
            lv_timer_resume(refr);
        // What changed while asleep was not marked: the whole screen, before the backlight
        lv_obj_invalidate(lv_display_get_screen_active(s_display));
        lv_refr_now(s_display);
    }
    s_asleep = false;
    Device::inst().setBrightness(255);
}

bool display_is_asleep() {
    return s_asleep;
}

// ============================================
// Dynamic buffer management
// ============================================
int display_get_buffer_lines() {
    return s_bufLines;
}

int display_get_boot_lines() {
    return s_bootLines;
}

bool display_set_buffer(DisplayBuffer size) {
    if (!s_display) {
        Serial.println("[Display] Error: display not initialized");
        return false;
    }

    int targetLines = display_buffer_lines(size);

    if (s_bufLines == targetLines) {
        Serial.printf("[Display] Buffer already %d lines\n", s_bufLines);
        return true;
    }

    size_t newSize = bufferRowBytes(display_get_width(), s_format) * targetLines;
    size_t oldSize = s_bufSize;

    Serial.printf("[Display] Resize: %d -> %d lines (need %u bytes)\n",
                  s_bufLines, targetLines, (unsigned)newSize);
    Serial.printf("[Display] DRAM before free: %u bytes\n",
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    // Free old buffer first to make room
    lv_color_t* oldBuf = s_buf;
    s_buf = nullptr;

    if (oldBuf) {
        heap_caps_free(oldBuf);
        Serial.printf("[Display] Freed old buffer (%u bytes), DRAM now: %u\n",
                      (unsigned)oldSize,
                      (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    }

    // Allocate new
    lv_color_t* newBuf = (lv_color_t*)heap_caps_malloc(newSize, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

    if (!newBuf) {
        Serial.printf("[Display] FAILED: not enough DRAM for %d lines\n", targetLines);
        // Restore old size as fallback
        newBuf = (lv_color_t*)heap_caps_malloc(oldSize, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (newBuf) {
            s_buf = newBuf;
            lv_display_set_buffers(s_display, s_buf, nullptr, s_bufSize, LV_DISPLAY_RENDER_MODE_PARTIAL);
            Serial.println("[Display] Restored previous buffer size");
        } else {
            Serial.println("[Display] CRITICAL: Cannot allocate ANY buffer!");
        }
        return false;
    }

    s_buf      = newBuf;
    s_bufSize  = newSize;
    s_bufLines = targetLines;

    lv_display_set_buffers(s_display, s_buf, nullptr, s_bufSize, LV_DISPLAY_RENDER_MODE_PARTIAL);

    Serial.printf("[Display] OK: buffer now %d lines, DRAM free: %u\n",
                  s_bufLines, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    Serial.flush();
    return true;
}
