#if defined(ARDUINO) && (TELA_AUDIO_RECORDER || TELA_AUDIO_NS4168)
#include "console/pcm_monitor.h"
#include "hal/audio_output.h"
#include <Arduino.h>
#include <atomic>
#include <cstring>

namespace PcmMonitor {
namespace {
constexpr unsigned Frames = Audio::BlockFrames;
constexpr unsigned LeaseMs = 2200;
constexpr unsigned NormalSpeed = 115200;
constexpr unsigned MonitorSpeed = 921600;
constexpr char Request[] = "audio monitor";
constexpr char Keep[] = "audio keep";
constexpr char Release[] = "audio off";
static_assert(Audio::Rate == 24000 && Frames == 128, "Update TPCM negotiation");

// ESP32-S3 is little endian. Sequence gaps let the host detect dropped audio.
struct Packet {
    char magic[4] = {'T', 'P', 'C', 'M'};
    uint16_t sequence = 0;
    uint16_t sum = 0;
    int16_t pcm[Frames];
};
static_assert(sizeof(Packet) == 264, "Unexpected TPCM padding");
std::atomic<bool> enabled{false};
std::atomic<bool> writing{false};
uint32_t lastKeep = 0;
uint16_t sequence = 0;

void release() {
    enabled.store(false);
    while (writing.load())
        delay(1);
    Serial.flush();
    Serial.updateBaudRate(NormalSpeed);
}
}

void configure() {
    // Reserve room for bursts before HardwareSerial starts. No audio queue
    // is allocated in standard builds that don't enable an audio route.
    Serial.setTxBufferSize(2048);
}

bool consume(const char* line) {
    if (enabled.load()) {
        if (std::strcmp(line, Release) == 0)
            release();
        else if (std::strcmp(line, Keep) == 0)
            lastKeep = millis();
        return true;
    }
    if (std::strcmp(line, Request) != 0)
        return false;
    Serial.println("TPCM 1 921600 24000 128");
    Serial.flush();
    Serial.updateBaudRate(MonitorSpeed);
    lastKeep = millis();
    enabled.store(true);
    return true;
}

void poll() {
    if (enabled.load() && millis() - lastKeep >= LeaseMs)
        release();
}

void submit(const int16_t* samples, size_t count) {
    if (count != Frames || !enabled.load())
        return;
    writing.store(true);
    if (enabled.load()) {
        const uint16_t id = sequence++;
        // Never delay synthesis for a slow or disconnected listener.
        if (Serial.availableForWrite() >= int(sizeof(Packet) + 32)) {
            Packet packet;
            packet.sequence = id;
            unsigned sum = id;
            for (unsigned i = 0; i < Frames; ++i) {
                packet.pcm[i] = samples[i];
                sum += static_cast<uint16_t>(samples[i]);
            }
            packet.sum = static_cast<uint16_t>(sum);
            const auto* bytes = reinterpret_cast<const uint8_t*>(&packet);
            Serial.write(bytes, sizeof(packet));
        }
    }
    writing.store(false);
}
}
#endif
