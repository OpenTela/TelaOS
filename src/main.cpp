/**
 * TelaOS - Main Entry Point
 * PlatformIO / Arduino
 */

#include <Arduino.h>
#include <lvgl.h>
#include "esp_heap_caps.h"
#include "hal/display_hal.h"
#include "utils/memory_manager.h"
#include "core/app_manager.h"
#include "core/state_store.h"
#include "ui/ui_task.h"
#include "core/core.h"
#include "utils/task_queue.h"
#include "console/console.h"
#include "console/serial_transport.h"
#include "console/pcm_monitor.h"
#include "core/call_queue.h"

/// Global Core instance — single owner of DynamicApp and Store
Core g_core;
#include "ble/ble_bridge.h"
#include "ble/bin_transfer.h"
#include "ble/bin_receive.h"
#include "ota/ota_receive.h"
#include "ota/ota_confirm.h"
#include "core/crash_log.h"
#include "core/heap_stats.h"
#include "ui/ui_shade.h"
#include "ui/ui_clipboard.h"
#include "native/counter_app.h"

// The stack of the loop task, where all of TelaOS runs: 16 KB, not Arduino's 8. LVGL draws an
// object nested in another inside its parent's call, 560 bytes of stack a level on the watch, and
// an HTML page nests 11-13 objects deep; building a page goes as deep as its markup. On 8 KB the
// watch rebooted on the calculator ("Stack canary watchpoint triggered (loopTask)"). The simulator
// runs the firmware on this stack and stops where it would run out (sim/sim_stack.h). It is DRAM
#include "core/script_features.h"
// The JS parser and callbacks share this task with LVGL. Its size also sets
// the simulator's stack guard and the corresponding DRAM reservation.
SET_LOOP_TASK_STACK_SIZE(ScriptFeatures::loopStack);

// BOOT button — PIN_BOOT from board_config.h
static volatile bool g_buttonPressed = false;
static unsigned long g_lastButtonTime = 0;

void IRAM_ATTR buttonISR() {
    unsigned long now = millis();
    if (now - g_lastButtonTime > 300) {
        g_buttonPressed = true;
        g_lastButtonTime = now;
    }
}

void setup() {
    CrashLog::boot();  // before anything can crash: this run's record for the next boot
    HeapStats::begin();  // failed allocations are counted from here (sys mem)
#if TELA_AUDIO_RECORDER || TELA_AUDIO_NS4168
    PcmMonitor::configure();
#endif
    Serial.begin(115200);
    delay(500);
    
    Serial.println("\n========================================");
    Serial.printf("  TelaOS v%s\n", Console::OS_VERSION);
    Serial.println("  PlatformIO Edition");
    Serial.println("========================================\n");
    
    // Check PSRAM availability
    Serial.printf("[PSRAM] Total: %u bytes\n", ESP.getPsramSize());
    Serial.printf("[PSRAM] Free:  %u bytes\n", ESP.getFreePsram());
    void* psramTest = heap_caps_malloc(1024, MALLOC_CAP_SPIRAM);
    if (psramTest) {
        Serial.println("[PSRAM] Allocation test: OK");
        heap_caps_free(psramTest);
    } else {
        Serial.println("[PSRAM] Allocation test: FAILED!");
    }
    
    // BLE is initialized on-demand when app requires it (via <network/> tag in <config>)
    Serial.printf("[Heap] Before Display: %d bytes free\n", ESP.getFreeHeap());
    
    if (!display_init()) {
        Serial.println("[ERROR] Display init failed!");
        return;
    }
    
    Serial.printf("[Heap] After Display: %d bytes free\n", ESP.getFreeHeap());
    
    g_core.store().onChange([](const P::String& name, const VarValue& value) {
        ui_update_bindings(name.c_str(), Store::valueToString(value).c_str());
    });
    
    display_lock();
    Shade::instance().init();
    UI::ClipboardMenu::init();
    display_unlock();
    
    App::Manager::instance().init();
    
    #ifdef PIN_BOOT
        pinMode(PIN_BOOT, INPUT_PULLUP);
        attachInterrupt(digitalPinToInterrupt(PIN_BOOT), buttonISR, FALLING);
    #endif

    Serial.println("\n[Ready] TelaOS running!");
    Serial.println("Press BOOT button to return to launcher\n");
}

void loop() {
    // Serial commands via SerialTransport
    static char cmdBuf[256];
    static int cmdPos = 0;
    static int cmdId = 0;
#if TELA_AUDIO_RECORDER || TELA_AUDIO_NS4168
    PcmMonitor::poll();
#endif
    while (Serial.available()) {
        char c = Serial.read();
        if (c == '\n' || c == '\r') {
            if (cmdPos > 0) {
                cmdBuf[cmdPos] = '\0';
#if TELA_AUDIO_RECORDER || TELA_AUDIO_NS4168
                if (PcmMonitor::consume(cmdBuf)) {
                    cmdPos = 0;
                    continue;
                }
#endif
                auto result = Console::exec(cmdBuf);
                Console::SerialTransport::instance().sendResult(++cmdId, result);
                cmdPos = 0;
            }
        } else if (cmdPos < (int)sizeof(cmdBuf) - 1) {
            cmdBuf[cmdPos++] = c;
        }
    }
    
    if (g_buttonPressed) {
        g_buttonPressed = false;
        auto& mgr = App::Manager::instance();
        if (!mgr.inLauncher()) {
            Serial.println("[BOOT] Returning to launcher...");
            mgr.returnToLauncher();
        }
    }
    
    CallQueue::process();
    
    // Process BLE only if initialized
    if (BLEBridge::isInitialized()) {
        BLEBridge::processBleQueue();
        
        // Send binary transfer chunks (screenshot, app pull, app list, etc.)
        if (BinTransfer::isInProgress()) {
            BinTransfer::sendNextChunk();
        }
        
        // Deferred save after BLE receive completes (LittleFS needs main loop stack)
        BinReceive::process();

        // Deferred firmware flash after BLE OTA receive completes
        OtaReceive::process();
    }
    
    App::Manager::instance().processPendingLaunch();

    const uint32_t now = millis();
    CrashLog::tick(now);
    OtaConfirm::tick(now);  // a new firmware that got here and ran 20 s is kept

    display_lock();
    UI::processTasks();  // Process UI update tasks from state changes
    MemoryManager::instance().balanceDisplay();
    lv_timer_handler();
    display_unlock();
    
    delay(5);
}
