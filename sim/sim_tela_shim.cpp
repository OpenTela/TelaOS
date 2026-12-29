// sim_tela_shim.cpp — what the ESP32 Arduino core provides on the watch, for the simulator:
// global objects, log_printf, the clock and the flash file system.
#include "sim_tela.h"
#include "sim_host_path.h"
#include "../src/utils/timezone.h"
#include <chrono>
#include <cstdlib>

#include "Arduino.h"
#include "LittleFS.h"  // TelaCI's in-memory LittleFS: same API, already covered by their tests
#include "Wire.h"
#include "freertos/timers.h"
#include "lvgl.h"

#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

SerialClass Serial;
TwoWire Wire;
TwoWire Wire1;
EspClass ESP;
LittleFSClass LittleFS;

// LV_STDLIB_CUSTOM: TelaOS's lv_custom_alloc.cpp provides malloc/realloc/free but not the
// monitor/test hooks. On the watch --gc-sections drops their only callers.
extern "C" void lv_mem_monitor_core(lv_mem_monitor_t* mon) {
    std::memset(mon, 0, sizeof(*mon));
}
extern "C" lv_result_t lv_mem_test_core(void) { return LV_RESULT_OK; }

extern "C" int log_printf(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    const int n = std::vprintf(fmt, args);
    va_end(args);
    return n;
}

namespace {
uint32_t g_ms = 0;
bool scriptedClock = true;
int64_t clockShift = 0;
std::string originalZone;
bool hadZone = false;
std::function<void(uint32_t)> g_delay_hook;
}  // namespace

// Firmware and Lua read the same clock. Uptime and timers never use the wall clock.
extern "C" time_t TELA_TIME_WRAPPER(time_t* t) {
    const time_t now = SimTela::clockSource() + clockShift;
    if (t) *t = now;
    return now;
}

uint32_t sim_millis() { return g_ms; }

void sim_delay(uint32_t ms) {
    g_ms += ms;
    SimTimers::run(g_ms);  // the timer task: what came due while the firmware waited
    if (g_delay_hook) g_delay_hook(ms);
}

namespace SimTela {

void initializeClock(bool automated) {
    scriptedClock = automated;
    const auto* zone = std::getenv("TZ");
    hadZone = zone != nullptr;
    originalZone = zone ? zone : "";
    restoreLocalZone();
}

time_t clockSource() {
    // Reproducible robot screenshots start on 2026-10-30 at 10:09:30 UTC.
    if (scriptedClock)
        return 1793354970 + static_cast<time_t>(g_ms / 1000);
    using HostClock = std::chrono::system_clock;
    return HostClock::to_time_t(HostClock::now());
}

void setClockShift(int64_t seconds) {
    clockShift = seconds;
}

int64_t savedClockShift() {
    // A replay starts at the same epoch with zero uptime. Restore the last
    // confirmed time there. An interactive clock keeps advancing on the host.
    return scriptedClock ? clockShift + g_ms / 1000 : clockShift;
}

void restoreLocalZone() {
    if (scriptedClock || hadZone) {
        setLocalTimezone(scriptedClock ? "UTC0" : originalZone.c_str());
        return;
    }
#ifdef _WIN32
    _putenv_s("TZ", "");
    _tzset();
#else
    unsetenv("TZ");
    tzset();
#endif
}

uint32_t now() { return g_ms; }

void setDelayHook(std::function<void(uint32_t)> h) { g_delay_hook = std::move(h); }

int flashData(const std::filesystem::path& data_dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    int files = 0;
    for (auto it = fs::recursive_directory_iterator(data_dir, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec)) {
        const auto status = it->status(ec);
        if (ec)
            break;
        const std::string rel = "/" + Sim::pathUtf8(it->path().lexically_relative(data_dir));
        if (fs::is_directory(status)) {
            LittleFS.mkdir(rel.c_str());
        } else if (fs::is_regular_file(status)) {
            std::ifstream in(it->path(), std::ios::binary);
            if (!in)
                return -1;
            in.exceptions(std::ios::badbit);
            try {
                const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                LittleFS.writeFile(rel.c_str(), bytes.data(), bytes.size());
            } catch (const std::ios_base::failure&) {
                return -1;
            }
            ++files;
        }
    }
    return ec ? -1 : files;
}

}  // namespace SimTela
