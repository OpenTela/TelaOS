#if defined(BOARD_ESP4848S040) && (TELA_AUDIO_NS4168 || TELA_AUDIO_RECORDER)
#include "esp4848s040.h"
#include "audio/pcm_recorder.h"
#include "console/pcm_monitor.h"
#include "hal/audio_output.h"
#include "hal/sdcard.h"
#include "utils/psram_alloc.h"
#include "utils/log_config.h"
#include "driver/i2s.h"
#include "driver/gpio.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdlib>

namespace {
constexpr i2s_port_t Port = I2S_NUM_0;
constexpr unsigned Frames = Audio::BlockFrames;
constexpr unsigned BlockBytes = Frames * 2 * sizeof(int16_t);
constexpr unsigned TaskStack = 4096;
constexpr unsigned WriterStack = 5120;
constexpr char TAG[] = "I2S";

bool openPort() {
    i2s_config_t config{};
    config.mode = static_cast<i2s_mode_t>(I2S_MODE_MASTER | I2S_MODE_TX);
    config.sample_rate = Audio::Rate;
    config.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
    config.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
    config.communication_format = I2S_COMM_FORMAT_STAND_I2S;
    config.dma_buf_count = 5;
    config.dma_buf_len = Frames;
    config.tx_desc_auto_clear = true;
    const auto installed = i2s_driver_install(Port, &config, 0, nullptr);
    if (installed != ESP_OK)
        return false;
    i2s_zero_dma_buffer(Port);
#if TELA_AUDIO_NS4168
    i2s_pin_config_t pins{};
    pins.mck_io_num = I2S_PIN_NO_CHANGE;
    pins.bck_io_num = PIN_I2S_BCLK;
    pins.ws_io_num = PIN_I2S_WS;
    pins.data_out_num = PIN_I2S_DOUT;
    pins.data_in_num = I2S_PIN_NO_CHANGE;
    if (i2s_set_pin(Port, &pins) == ESP_OK)
        return true;
    i2s_driver_uninstall(Port);
    return false;
#else
    // Recorder only. Use the same hardware sample clock and DMA without
    // connecting the peripheral to any GPIO on an unknown assembly.
    return true;
#endif
}

void closePort() {
    i2s_zero_dma_buffer(Port);
    i2s_driver_uninstall(Port);
#if TELA_AUDIO_NS4168
    gpio_reset_pin(static_cast<gpio_num_t>(PIN_I2S_DOUT));
    gpio_reset_pin(static_cast<gpio_num_t>(PIN_I2S_WS));
    gpio_reset_pin(static_cast<gpio_num_t>(PIN_I2S_BCLK));
#endif
}

// A short exclusive FAT filename avoids replacing any previous take.
using Filename = std::array<char, 32>;
std::FILE* newFile(Filename& name) {
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        const unsigned id = esp_random() & 0x0FFFFFFF;
        std::snprintf(name.data(), name.size(), "%s/G%07X.WAV", Sd::mountPoint(), id);
        // newlib's fdopen needs fcntl, which the ESP-IDF FAT driver lacks.
        // C11 exclusive creation gives us a stream in a single VFS open.
        auto file = std::fopen(name.data(), "wbx");
        if (!file && errno == EEXIST)
            continue;
        if (!file) {
            LOG_E(Log::SD, "Cannot create take, errno=%d", errno);
            return nullptr;
        }
        LOG_I(Log::SD, "Recording %s", name.data());
        return file;
    }
    return nullptr;
}

#if TELA_AUDIO_RECORDER
class PanelTone final : public Audio::Tone {
public:
    unsigned set(unsigned hz) override { return panel().setPanelTone(hz); }
    unsigned frequency() const override { return panel().panelHz(); }
    void beginSequence() override { panel().setPanelTone(BACKLIGHT_PWM_HZ, true); }
    void retune(unsigned hz) override { panel().tunePanelSequence(hz); }
private:
    static Esp4848S040& panel() { return static_cast<Esp4848S040&>(Device::inst()); }
};
#endif

class Speaker final : public Audio::Output {
public:
#if TELA_AUDIO_RECORDER
    Audio::Tone* tone() override {
        static PanelTone panel;
        return &panel;
    }
#endif
    bool speaker() const override { return TELA_AUDIO_NS4168 != 0; }
    bool healthy() const override { return !failed_.load(); }
    bool recording() const override { return recorder_.active(); }
    std::string_view filename() const override { return path_.data(); }

    bool open(Audio::Source& source) override {
        if (source_ || !openPort())
            return false;
        source_ = &source;
        stop_.store(false);
        finished_.store(false);
        const auto created = xTaskCreatePinnedToCore(run, "tela-i2s", TaskStack, this, 4, nullptr, 0);
        if (created == pdPASS)
            return true;
        finished_.store(true);
        closePort();
        source_ = nullptr;
        return false;
    }

    bool record(bool begin) override {
        if (!begin)
            return finishRecording();
        if (!source_ || !healthy() || recording())
            return false;
        // Retire a failed take before opening another. Only the UI owns the mount.
        if (mounted_)
            finishRecording();
        if (!Sd::retainMount())
            return false;
        if (!recorder_.begin([this] { return newFile(path_); })) {
            Sd::releaseMount();
            return false;
        }
        mounted_ = true;
        writerDone_.store(false);
        const auto result = xTaskCreate(writeAudio, "tela-wav", WriterStack, this, 2, nullptr);
        if (result == pdPASS)
            return true;
        recorder_.stop();
        while (recorder_.service())
            vTaskDelay(1);
        writerDone_.store(true);
        finishRecording();
        return false;
    }

    void close() override {
        if (!source_)
            return;
        stop_.store(true);
        while (!finished_.load())
            vTaskDelay(1);
        finishRecording();
        closePort();
        source_ = nullptr;
        path_.fill(0);
        failed_.store(false);
    }

private:
    static void writeAudio(void* context) {
        auto& self = *static_cast<Speaker*>(context);
        while (self.recorder_.service())
            vTaskDelay(pdMS_TO_TICKS(15) + 1);
        self.writerDone_.store(true);
        vTaskDelete(nullptr);
    }

    bool finishRecording() {
        if (!mounted_)
            return false;
        recorder_.stop();
        while (!writerDone_.load())
            vTaskDelay(1);
        const bool saved = recorder_.release();
        Sd::releaseMount();
        mounted_ = false;
        return saved;
    }

    static void run(void* context) {
        auto& self = *static_cast<Speaker*>(context);
        while (!self.stop_.load()) {
            if (!self.render()) {
                self.failed_.store(true);
                self.recorder_.stop();
#if TELA_AUDIO_RECORDER
                self.tone()->set(0);
#endif
                break;
            }
        }
        self.finished_.store(true);
        vTaskDelete(nullptr);
    }

    bool render() {
        std::array<int16_t, Frames> pcm;
        std::array<int16_t, Frames * 2> stereo;
        source_->render(pcm.data(), Frames);
        for (unsigned i = 0; i < Frames; ++i) {
            // The amplifier selects one I2S slot. Mirror mono at a conservative level.
            const int16_t speaker = pcm[i] / 4;
            stereo[2 * i] = speaker;
            stereo[2 * i + 1] = speaker;
        }
        size_t bytes = 0;
        const auto sent = i2s_write(Port, stereo.data(), BlockBytes, &bytes, pdMS_TO_TICKS(60));
        if (sent != ESP_OK || bytes != BlockBytes)
            return false;
        recorder_.submit(pcm.data(), Frames);
        PcmMonitor::submit(pcm.data(), pcm.size());
        return true;
    }

    Audio::Source* source_ = nullptr;
    Filename path_{};
    Audio::Recorder recorder_;
    bool mounted_ = false;
    std::atomic<bool> writerDone_{true};
    std::atomic<bool> finished_{true};
    std::atomic<bool> stop_{false};
    std::atomic<bool> failed_{false};
};
} // namespace

Audio::Output* Esp4848S040::audioOutput() {
    static Speaker output;
    return &output;
}
#endif
